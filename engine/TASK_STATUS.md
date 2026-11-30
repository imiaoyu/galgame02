# 任务进度：画布节点图三大编辑功能

工作目录：G:\code\galgame02\engine

## 已确认现状（grep / 读码结论）
- `SelectionModel` 已有 `set_single` / `toggle` / `set_many` / `clear` / `contains` / `active` / `ids`（selection.h/.cpp），可直接驱动多选。
- `RemoveNodeCommand(scene,index,selection,clear_refs)` 已支持"删一个节点 + 可选清空指向它的引用 + undo 原样恢复引用"，批量删除要新增 `RemoveNodesCommand` 而非循环单删。
- 连线语义单一真相源 `node_link_edit.h`：`out_slots` / `dispatch_node_link_target` / `PendingLink`；画布与 test_core.cpp 共用。
- 画布选中态按 node_id 比对（`core::selected_node_id`），选区实体约定 EntityId = 下标+1（scene_ops.h）。
- 搜索过滤复用 `gal::util::contains_case_insensitive`（ASCII 折叠 + 中文按字节）。
- 测试：gal_tests=tests/test_core.cpp（禁改），gal_engine_tests=tests/test_engine.cpp（可追加）。

## 待办清单
- [ ] 1. `node_commands.h/.cpp`：新增 `RemoveNodesCommand`（一条历史批量删除 + 可选清引用 + undo 全还原）。
- [ ] 2. `node_link_edit.h`：补批量删除引用统计、框选命中、搜索过滤、已有连线目标端命中四处共享纯函数（供画布 + 单测共用）。
- [ ] 3. `node_graph_panel.h`：扩展状态（框选 / 多选拖动 / 搜索 / 已有连线改目标 / 批量删除确认）。
- [ ] 4. `node_graph_panel.cpp`：框选拖拽、Ctrl/Shift 点选、批量删除（确认框 N 节点 M 悬空）、批量移动、搜索框 + 高亮淡化 + 回车跳转、拖已有连线目标端改目标（幂等）。
- [ ] 5. `tests/test_engine.cpp`：追加框选命中 / 批量删除引用计数 / 搜索过滤 / 连线端点重定位断言。
- [ ] 6. 构建 + 跑 gal_tests / gal_engine_tests / build-app，三者全绿。

## 关键设计决策
- 批量删除：**降序擦除**保留下标有效，undo **升序插回**并按下标偏移补偿引用位置（复用 RemoveNodeCommand 的补偿思路）。
- 连线端点改目标：拖已有连线的目标端 = 临时线固定端落在**源节点输出口**，落点菜单/幂等判断全部复用 `dispatch_node_link_target`（目标相同不入历史）。
- 批量移动：一个选中节点被拖时记录整组下标，各发一条 `MoveNodeCommand`。
