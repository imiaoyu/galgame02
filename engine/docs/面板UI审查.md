# 面板 UI 审查：框架显示与操作逻辑

> 审查时间：2026-11-25 ｜ 审查对象：编辑器全部面板 + 游戏模式覆盖层
> 方法：逐文件读代码（file:line 证据）+ 1600×900 / 1100×700 两种窗口实测截图
> 结论：**已修 3 个崩溃级问题 + 3 个覆盖层状态问题**；其余按 P1/P2 列出待修

---

## 一、本次已修复（已构建、测试全绿：669 + 119）

| 问题 | 证据 | 后果 | 修法 |
| --- | --- | --- | --- |
| 节点图右键菜单越界读 | `node_graph_panel.cpp:427-430` 用 `context_node_` 直接索引 `scene->nodes` | 右键最后一个节点 → 按 Delete → 菜单仍开着 → 读 `nodes[size]`，可能崩溃 | 弹窗开头校验下标，失效即清空；改用 `has_node` 分支 |
| 删除节点后菜单不关 | `node_graph_panel.cpp:441-452` 删除后保持弹窗 | 再点一次删除，删的是"顶上来的另一个节点" | 删除成功即 `CloseCurrentPopup()` + 清 `context_node_` |
| 舞台预览悬空指针（UAF） | `preview_panel.cpp:58-63` 重建 key 只有 `entity + scene->id`；`StoryRunner` 持 `const Node*`（`story_runner.h:107`） | 载入示例工程后预览不重建 → 读已释放内存 | `AppContext::project_generation` 代次 + 预览比对代次强制丢弃 |
| 覆盖层点击穿透 | `editor_app.cpp:841` 只判 `save_overlay_` | 回看/设置里点控件会顺带推进对白 | 三个覆盖层统一拦截 |
| 覆盖层键盘穿透 | `editor_app.cpp:968` 选项/推进分支不判覆盖层 | 设置窗口里按回车会选中背后看不见的选项 | 加覆盖层前置条件 |
| 覆盖层状态残留 | `exit_game()` 只清 `save_overlay_`；F1 无 `game_mode_` 判断 | 上一局开着回看/设置，下一局开场就浮着；编辑模式按 F1 会留残留 | 三处统一清零；F1 加游戏模式判断；Esc 优先关覆盖层 |

---


## 一·补：G-01 / G-02 / G-03 已修复（2026-11-25 第二批）

| ID | 修复内容 | 验证 |
| --- | --- | --- |
| G-01 Inspector | `IEditable` 由「返回 `Value*`」改为 `get_field/set_field`；新增 `NodeEditable`（按 `scene_id + node_id` 每次重解析，不缓存 `Node*`）；注册 `DialogueNode` 六字段元数据；provider 的 `type_name` 对齐；行控件加 `PushID`；无写句柄时置灰 | 截图 `insp_final.png`：内容/标识两组、说话人/对白/语音/标题/指令数全部显示 |
| G-02 剧情编辑撤销 | 文本与数值改为「激活记 before、失焦提交」；`pending` 从单槽全局改为按 ImGui 控件 ID 的 map，并在场景/节点/工程代次变化时清空；控件 ID 加节点身份（`PushID(node.id)`） | 722 断言；新增选项增删顺序、Condition 真假分支、Sprite 数值、失效定位用例 |
| G-03 设计器颜色 ID | `color_source` 加 `PushID(label)/PopID()`，四组颜色各用独立 ID | 代码核对；四组控件 ID 不再相同 |

**同批修掉的审查阻断（均为本批新引入或既有的静默错误）：**

| 编号 | 问题 | 修法 |
| --- | --- | --- |
| B1 | Condition 的「真/假 → 节点」被映射到 `target_node`：下拉会回弹，撤销改错字段 | `ActionField` 增加 `TrueNode/FalseNode`，label/get/set 与面板调用同步 |
| B2 | `NodeEditable` 缓存按 `EntityId` 且在 node_id 变化时销毁 → 历史里的裸指针悬空（UAF） | 缓存键改 `scene_id/node_id`，只增不删；节点消失时 `resolve_node` 返回空、命令安全失败 |
| B3 | 句柄用「当前激活场景」解析 → 跨场景撤销把 A 的旧值写进 B 的同名节点 | 句柄记录 `scene_id`，用 `find_scene(scene_id)` 解析 |
| B4 | 单槽 pending：点上方控件会让下方控件用别人的 before 提交（标题文本写进对白）；Action 控件 ID 不含节点 → 切节点后缓冲串用 | pending 改 `map<ImGuiID, before>`；`draw_action` 加 `PushID(node.id)` |

**仍未做（下一批）：** Inspector 对「节点没有 Say」的字段会显示成可编辑但写入失败（应标记 `missing` 并置灰）；编辑被控件消失打断时不补交命令；`AddChoiceCommand` 对越界下标是夹到末尾而非失败；Inspector 与剧情编辑改同一字段走两条命令路径（撤销标签不同），建议后续统一到 Action 级命令。

## 二、待修：P1（功能不可用或明显错误）

| # | file:line | 问题 | 复现 | 后果 | 建议 |
| --- | --- | --- | --- | --- | --- |
| ~~1~~ 已修复 | `inspector_panel.cpp`、`editor_app.cpp:65`、`sample_scene.h:164` | Inspector 恒空：`context_.meta` 从未注册任何 ComponentMeta；provider 的 `type_name="DialogueNode"`，唯一元数据叫 `"DialogueLine"`；`editable_for()` 恒 `nullptr` | 打开「属性」标签、选中任意节点 | 属性面板永远「没有匹配的字段」，等于没有 Inspector | `initialize()` 里 `meta.add(dialogue_component_meta())`；统一 type_name；`editable_for` 返回真正的 IR 适配器，否则控件应禁用 |
| ~~2~~ 已修复 | `dialogue_editor_panel.cpp` | `if (InputText(...) && IsItemDeactivatedAfterEdit())` 的组合永远不成立（LiveEdit 下失活那帧 InputText 返回 false） | 改对白 → 失焦 → Ctrl+Z | 文本改动**永不进撤销栈**，Ctrl+Z 撤掉的是更早的无关命令 | 拆成两次判定：`IsItemActivated()` 记 before、`IsItemDeactivatedAfterEdit()` 提交，before 存成员 |
| ~~3~~ 已修复 | `dialogue_editor_panel.cpp` | 语音、选项文本/目标、增删选项、淡入淡出、等待时长、节点标题、设入口：**直接写 IR** | 改任一项 → Ctrl+Z | 全部不可撤销，与「命令是唯一写 IR 入口」的约定冲突 | 补 `SetChoiceFieldCommand` / `AddChoiceCommand` / `RemoveChoiceCommand` / `SetNodeTitleCommand` / `SetEntryNodeCommand` |
| 4 | `editor_app.cpp:1001`、`615-633` | 菜单栏只在编辑模式绘制，但「运行」菜单里的游戏项（返回编辑器/存档/回看/设置/快速存读档 16）只在游戏模式显示 | 进游戏后找菜单 | 整组游戏功能不可达；槽位 16 的快速存读档没有任何快捷键 | 游戏模式也画一条极简菜单栏，或把这些项拆成 HUD 按钮 |
| 5 | `save_overlay.cpp:21-22,52` | 存档窗口硬编码 760×716 且 `ImGuiCond_Always` | 1100×700 窗口 / 720p 最大化 | 第 4 行槽位与底部按钮被裁到屏外，点不到 | 每帧按 `WorkSize` 夹取尺寸，加 `NoResize`；网格本来就有滚动 |
| ~~6~~ 已修复 | `ui_designer_panel.cpp` | 四个颜色行共用 `##source` / `##custom_color`，`color_source` 内没有 `PushID` | 设计器里改边框/文字/悬停颜色 | 只有第一行响应，改别的会改到填充色，弹窗串位 | `color_source` 里 `PushID(label)`，或 id 加字段后缀 |
| 7 | `dialogue_editor_panel.cpp:53,204-206` | `node_ref_combo` 用 `SetNextItemWidth(-1)` 占满整行，其后 `SameLine()+Button("×")` 被推出右边界 | 选项行的目标节点下拉 | 删除选项的 × 点不到，选项无法删除 | 宽度改为 `-(按钮宽+间距)` |
| 8 | `validation_panel.cpp:92-97` | 校验问题用 `Selectable(label)` 不换行、无省略 | 右栏 300–435px、文案较长 | 错误后半句被硬切，校验面板失去作用 | 全宽命中区 + `TextWrapped` 文案，或加 tooltip |
| 9 | `ui_designer_panel.cpp:249,657` | 设计器三列 0.16/0.46/0.38，属性表再 0.38/0.62 | 1600 宽已出现「列表项高（0=自动）」裁字，1100 更严重 | 看不出在调哪个属性 | 三列改 0.14/0.40/0.46，属性表 0.32/0.68；窄于阈值时标签换行 |
| 10 | `editor_app.cpp:373`、`scene_ops.cpp:47` | 命令历史全局，切场景不清历史也不记录命令属于哪个场景 | 场景 A 加节点 → 切到 B → Ctrl+Z | 看不见的 A 被改；选区被写到 B 的无关节点 | 命令带 `scene_id`，跨场景撤销时先切场景；或按场景分栈 |
| 11 | `asset_browser_panel.cpp:47-50` | 双击资源直接 insert IR，不走 CommandBus | 双击背景 → Ctrl+Z | 指令撤不掉，且无"写成功"反馈 | 用 `AppendActionCommand` 派发，并提示插入位置 |
| 12 | `node_graph_panel.cpp:107-130`、`390` | 顶部工具栏与底部提示均为单行 `SameLine`，窄窗口被裁（实测 1100 下「重置视图」「拖拽标题移…」被切） | 1100×700 | 按钮点不到、提示缺字 | 按 `GetContentRegionAvail().x` 决定换行；提示改两行或加 tooltip |

---

## 三、待修：P2（体验与一致性）

| 区域 | 问题 | 证据 |
| --- | --- | --- |
| 停靠比例 | 右栏 ratio 相对"切掉左栏后的剩余宽度"计算，配置 0.34 实际约 27%（1600 下 435px，1100 下 299px） | `dock_host.cpp:55-73` |
| 布局持久化 | 每次启动无条件 `DockBuilderRemoveNode` 重建，用户调过的分割条/停靠重启即还原 | `dock_host.cpp:52-82` |
| 语义色 | 红/绿/黄大量写死 RGBA，切浅色主题对比度失控（`DangerFg` 等 token 已存在却不用） | `validation_panel.cpp:10-12`、`editor_app.cpp:171`、`asset_browser_panel.cpp:109`、`node_graph_panel.cpp:30` |
| Tab 配色 | 未映射 `ImGuiCol_Tab*`，浅色主题下标签仍是默认深灰蓝 | `theme_manager.cpp:36-73` |
| DPI | 字号固定 19、`apply(1.0f)` 永远传 1，`Theme::font_size_*` 未使用；4K/150% 下界面偏小 | `sdl_imgui_host.h:31`、`editor_app.cpp:991` |
| 资源浏览器 | 表格吃掉全部剩余高度，统计行被推到窗口外；目标行/路径列无换行与 tooltip；单击无选中态 | `asset_browser_panel.cpp:75,94,122` |
| 校验面板 | 「重新校验/统计/仅错误」挤一行，窄栏下「仅错误」被裁；报告 1 秒节流可能指向已删节点 | `validation_panel.cpp:55-72` |
| 设计器 | 表格高度硬下限 160，窗口很矮时父子双层滚动互相抢滚轮 | `ui_designer_panel.cpp:302` |
| 舞台 | 最小高 240 会超出可用高度，预览出现多余滚动、底部对话框被裁 | `runtime_stage.cpp:572` |
| 回看/设置 | 固定 620×440 / 520 宽，小窗口下超出视口 | `editor_app.cpp:1061,1084` |
| 工程树 | 长节点标题与状态消息不省略、无 tooltip | `editor_app.cpp:161,180` |
| 设计器选中 | `selected_ < 0` 每帧被纠正为 0，永远无法真正取消选中 | `ui_designer_panel.cpp:236` |
| 设计器脏标记 | 只有"面板内按 Ctrl+S"才清；鼠标点菜单保存不清，保存失败也清，切工程不清 | `ui_designer_panel.cpp:245` |
| 保存原子性 | `ofstream(trunc)` 直接覆盖，磁盘满/断电会留下 0 字节工程 | `ir_document.cpp:291` |
| 退出确认 | 关窗口直接退出，没有未保存提示（也没有全局 dirty） | `editor_app.cpp:920` |
| 死代码 | `SelectionModel::add_listener` 与 `Panel::on_selection_changed` 无人调用/重写；选中变化没有事件通道 | `selection.h:29`、`panel.h:46` |

---

## 四、误报（已实测排除）

- **字体缺 ↑↓ ★ ●**：审查推测 glyph range 缺 0x2190–21FF / 25A0–25FF / 2600–26FF，会出豆腐块。
  实测 1100×700 截图里 `★`、`↑ ↓ ✕`、`●` 全部正常渲染（来自 `ChineseSimplifiedCommon` 覆盖），**不成立**。
- **`ImVec2(0, -36)` 负高度**：只出现在固定 716 高的存档窗口内，本身安全；风险只在"屏幕比窗口矮"（见 P1-5）。

---

## 五、建议修复顺序

1. **P1-1 Inspector**（属性面板等于不存在，影响"可视化编辑"的完整度）
2. **P1-2 / P1-3 剧情编辑撤销**（当前 Ctrl+Z 会撤错东西，比"不能撤销"更糟）
3. **P1-6 设计器颜色 ID**（改边框色却改了填充色，属于静默改错数据）
4. **P1-5 存档窗口自适应**（小屏/720p 直接玩不了存档）
5. **P1-4 游戏模式菜单**、P1-7/8/9/12 布局裁切（一批窗口自适应改动）
6. P1-10/11 命令化收尾（切场景历史、资源插入），P2 按主题分批

---

## 六、验证

| 项目 | 结果 |
| --- | --- |
| 构建 | `cmake --build build-app` 全绿（含本次 6 处修复） |
| 单测 | 669 项断言 0 失败；引擎闭环 119 项 0 失败 |
| 1100×700 实测 | `build-app/small_default.png`、`small_tab2.png`：工具栏/提示裁切复现；图标无豆腐块 |
| 1600×900 | `editor_undo_final.png`、`undo_ui.png` 正常 |

---

## 七、组件级面板功能审计与修复（2026-11-28）

> 方法：3 个并行审计 agent（游戏内 HUD / 玩家外壳 / 编辑器），逐面板逐控件核对"显示是否正常 + 点击是否生效"。
> 环境**无法注入合成鼠标**（键盘可、鼠标被隔离），除标题外拿不到实机截图，结论以读码 + 精确行号为主；
> 实锤缺陷均由集成负责人逐个读码亲核确认。实机观感项需在可点击环境用 `tools/capture_player.py` 补图复核。

### 7.1 已修复（构建全绿：gal_tests 1367 + gal_engine_tests 714，0 失败）

**游戏内（runtime_stage.cpp / gallery_page.cpp / player_app.cpp）**

| ID | 缺陷（玩家感受） | 根因 | 修复 |
| --- | --- | --- | --- |
| P1 | 隐藏功能栏/右列后，点空白处仍触发按钮 | `hud_hits_`/`rail_hits_` 的 clear 写在 `if(visible)` 内，隐藏后残留上一帧命中 | clear 移到 `if(visible)` 外，无条件清空（与 `choice_hits_` 同模式） |
| P2 | 右列「语音」看着能点、点了没反应 | 空 handler 却照常 hover 高亮+手型 | Voice 画成禁用态 + 不注册命中 |
| P3 | 画廊缩略图点了不放大 | CG 网格纯 `AddImage` 无命中检测 | 点已解锁图放大 + Esc 分层/点外/按钮关闭；未解锁双重兜底不可放大 |
| P4 | 功能栏「返回」禁用态仍吞点击 | 画成禁用观感却仍注册 hit | disabled 不注册命中 |
| P5 | HUD/选项文案可横向溢出压邻格 | flat 绘制路径无裁剪 | 两处加 `PushClipRect`，与对白文字的 break 保护对齐 |

**玩家外壳（save_overlay.cpp / game_ui.cpp / title_screen.cpp）**

| ID | 缺陷 | 根因 | 修复 |
| --- | --- | --- | --- |
| N1 | 按时间排序时损坏槽沉底、可能进不可见页，玩家看不到"这槽坏了" | 排序只吃 `existing`，损坏占位沉底且不参与分页 | 新增 `order_slots_for_grid` 并入损坏占位 + 兜底去重，`total_pages` 按合并后数量算，任何排序下损坏槽可见且所在页可达 |
| N2 | 设置「恢复默认」后全屏开关与真实窗口状态不符 | 只改数据未应用窗口模式 | 恢复默认补 `on_change()`（宿主已接 `apply_window_mode`），开关回显==窗口真实态 |
| N3 | 自动档损坏时状态栏说"暂无"、网格却是红损坏卡，自相矛盾 | `draw_status_left` 只查 `existing` | 新增"自动档已损坏，无法读取（原因）"分支（DangerFg），不再误报"暂无" |
| N4 | 存档卡「备注」画成输入框+"请点击输入备注"却无 handler（假可点） | 只画框无 InvisibleButton/InputText | 改纯展示「备注：暂无」，去掉输入框外观与可点暗示（方案甲） |
| N5 | 标题版本落款贴底（≈12px）易被裁 | 落款 y 未留安全边 | `bottom_margin = max(view.y*3.5%, 1.5×字号)` 按比例兜底 |

**编辑器（dialogue_editor_panel.cpp / editor_app.cpp / action_commands.h/.cpp）**

| ID | 缺陷 | 根因 | 修复 |
| --- | --- | --- | --- |
| S-01 | 「设为场景入口」点击生效但 Ctrl+Z 撤不回 | 直写 `scene->entry_node`，未走命令 | 新建 `SetSceneEntryCommand`（execute 捕获旧值+改 entry_node、undo 回写），工程树与剧情编辑器两处调用点改派发 |
| S-03 | 工程树节点 id 被硬截断成 `node_0…`，读不出完整 id | 窄列单行超出无省略/tooltip | 补 `SetItemTooltip("节点 id: %s")` 悬停显示全量 |

**新增单测**：`test_engine.cpp` 加 `test_scene_entry_command_undo()`（execute 改入口 / undo 回旧值 / redo 写回 / 节点不存在安全失败 / 空场景指针安全失败），已注册进 main。

### 7.2 审计确认无问题（正面结论）

- **无死按钮**：`Localization`/`Publish` 两个 TODO 面板是枚举占位、不进菜单，未暴露成可点击空壳。节点图"多选/批量删除/框选"已实现（`TASK_STATUS.md` 那条"未实现"记录过时）。
- **存档损坏隔离（A-06）正确落地**：损坏槽标红 + 只留删除 + 人话原因，显示/交互符合要求。
- **界面设计器功能栏按钮编辑区**（上轮新增）：勾选/动作下拉/文案/排序/删除/添加/恢复默认/极简一键，全部生效、入撤销历史、无 ID 冲突。
- **G-02 撤销 / G-03 颜色 ID 冲突** 无回归。
- 设置/存读档/记录/Esc 菜单的所有按钮都接了 handler、禁用判断方向正确（`page_menu_entry_button` 末尾 `return clicked && enabled` 拦掉禁用点击）。

### 7.3 待办（本轮未修，按优先级）

> 2026-11-28 续作：下列前 4 项已修，详见 §八。

| 级别 | 项 | 定位 | 状态 |
| --- | --- | --- | --- |
| 应修 | 场景标题 `scene->title`、`set_entry_scene` 仍直写不可撤销（与 S-01 同族） | `editor_app.cpp:363` 附近 | ✅ 已修（§八） |
| 建议 | 恢复默认会顺带重置界面语言（`ui_language`→`zh`） | `game_ui.cpp` 恢复默认分支 | ✅ 已修（§八） |
| 建议 | 记录页滚动条贴边几乎不可见 | `record_page.cpp:207` | ✅ 已修（§八） |
| 建议 | 排序切换时 `g_page` 不重置，可能被"跳页" | `save_overlay.cpp` | ✅ 已修（§八） |
| 建议 | Esc 底栏固定 7 格无「画廊」入口，与条目列不一致 | `game_page.cpp:156` | ⏸ 暂缓（跨文件协调，见 §八） |
| 建议 | 损坏槽不参与跨工程过滤（可能以损坏卡出现在别的工程网格上） | `save_overlay.cpp` | 未修 |
| 边界 | 作者把 ui.version 升到 2 后删掉设置页显示/语言三项，迁移不会补回 | `ui_layout.cpp` 迁移只在 version<2 跑 | 未修（设计取舍） |

### 7.4 实机复核清单（需可注入鼠标的环境）

沙箱鼠标注入不可用，以下**观感/手感**项读码已确认逻辑、但未像素级验证，建议本地跑 `tools/capture_player.py` 补图：
默认12项与极简5项 HUD 全貌、选项绶带悬停/选中态、覆盖层各页（存档/读档/回看/设置/记录/画廊/结局卡）、画廊放大态打开关闭、损坏槽删除流程、文案裁切的临界宽度。

---

## 八、遗留项续作（2026-11-28 第二批）

> 上轮三个续作 agent 异常结束（返回"无文本响应"/退化循环，**均未真正改文件**——用时间戳核实）。
> 集成负责人接手自己实现。构建全绿：gal_tests 1367 + gal_engine_tests **734**（新增 20 断言）0 失败。

### 8.1 已修

| 项 | 做法 | 文件 |
| --- | --- | --- |
| **场景标题可撤销** | 新建 `SetSceneTitleCommand`（execute 首次捕获旧 title/undo 回写）；工程树 `##scene_title` 改"InputText 绑临时缓冲 + `IsItemDeactivatedAfterEdit` 且值变了才派发"，避免每帧刷历史 | `action_commands.h/.cpp`、`editor_app.cpp` |
| **入口场景可撤销** | 新建 `SetEntrySceneCommand`（改 `project->entry_scene`，execute 校验场景存在+捕获旧值/undo 回写）；`set_entry_scene` 改为 `context_.commands.dispatch(...)`，两个调用点（工程树菜单/场景菜单）自动可撤销 | `action_commands.h/.cpp`、`editor_app.cpp` |
| **恢复默认保留语言** | 新增 `GameSettings::reset_preserving_language(current)`（玩法参数回默认、保留 `ui_language`、再 clamp 归一化）；恢复默认分支改调它，不再把用户选的语言偷偷改回 `zh` | `game_settings.h/.cpp`、`game_ui.cpp` |
| **记录页滚动条留白** | `track_x` 从 `view.x - pad_x*0.55`（贴边≈16px）改为 `view.x - max(view.x*2.5%, pad_x*1.2)`，轨道清晰可辨 | `record_page.cpp` |
| **排序切换重置页码** | 切「按槽号/按时间」时若模式真变了 `g_page=0`，避免旧页号把玩家"跳页"（点当前项不重置） | `save_overlay.cpp` |

**新增单测** `test_scene_title_and_entry_scene_and_language()`：场景标题命令 undo/redo/空指针、入口场景命令切换/undo/redo/不存在失败/空指针、恢复默认保留语言（玩法回默认 + 语言保留 + 默认仍 zh）。

### 8.2 暂缓 / 未修（诚实边界）

| 项 | 为何未做 |
| --- | --- |
| **Esc 底栏加「画廊」入口** | 底栏 7 格由 `kPageMenuItemCount` + `state.enabled/active[]` 数组驱动，而这些数组、`PageMenu` 枚举、`menu_action_of` 路由都在 `title_screen.cpp`（本轮禁改）。扩成 8 格需同时改 game_page + title_screen + 可能 player_app 映射，且布局按 7 等分硬算——**高频路径、回归风险大于收益**，按"宁可不动"原则暂缓。需跨文件协调时统一做。 |
| **损坏槽跨工程过滤** | 损坏档读不出 `project_name`，无法判断归属，故意在所有工程网格显示（保留"删掉坏档"入口）。要过滤需先解决"坏档归属"这个先有鸡还是先有蛋问题，本轮不动。 |
| **ui.version=2 工程删项不补回** | `from_json` 迁移只在 `version<2` 跑，属 screens-保留语义的有意取舍（不覆盖作者内容）。这类工程需编辑器「重置此屏幕」取回默认。 |
