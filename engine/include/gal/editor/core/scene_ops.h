#pragma once

// ---------------------------------------------------------------------------
// 场景 / 节点级编辑操作（纯逻辑，位于 core 层，不依赖 ImGui）。
//
// 集中处理三件此前散落在各面板里的事：
//   1. "当前编辑哪个场景" —— IR 支持多场景，但 UI 一直只看 entry_scene
//   2. "选区实体 <-> 节点下标"的换算 —— EntityId = 下标 + 1 的约定原先写了 4 遍
//   3. 新建节点的 id 分配与默认指令 —— 节点图/工程树/资源浏览器都要用
// ---------------------------------------------------------------------------

#include "gal/editor/core/app_context.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gal::editor::core {

// 选区实体约定：节点在 scene.nodes 中的下标 + 1；0 表示无效。
inline EntityId node_entity(std::size_t index) { return static_cast<EntityId>(index + 1); }

inline bool entity_to_node_index(EntityId id, std::size_t* out_index) {
    if (id == kInvalidEntity || out_index == nullptr) return false;
    *out_index = static_cast<std::size_t>(id - 1);
    return true;
}

// 当前编辑场景：context.active_scene 有效时用它，否则回退到入口场景 / 第一个场景。
ir::Scene* active_scene(ir::Project& project, const AppContext& context);
const ir::Scene* active_scene(const ir::Project& project, const AppContext& context);

// 切换当前编辑场景并清空选区（选区是场景内下标，跨场景无意义）。
void set_active_scene(ir::Project& project, AppContext& context, const std::string& scene_id);

// 当前选中的节点；未选中 / 越界返回 nullptr。
ir::Node* selected_node(ir::Project& project, const AppContext& context);
const ir::Node* selected_node(const ir::Project& project, const AppContext& context);

// 当前选中节点的稳定 id（node_id 口径）；未选中 / 越界返回空串。
// 节点图绘制选中态时用它和 node.id 比对，而不是直接比 EntityId（下标派生）：
// 节点增删 / 撤销后下标会变，但 node_id 不变，按 id 比对选中态才不会漂到别的节点。
std::string selected_node_id(const ir::Project& project, const AppContext& context);

// 选中指定场景中的某个节点（校验面板点击问题、树节点双击都走它）。
bool select_node(ir::Project& project, AppContext& context,
                 const std::string& scene_id, const std::string& node_id);

// 场景内未占用的节点 id（node_01 起，补零两位）。
std::string next_node_id(const ir::Scene& scene);
// 工程内未占用的场景 id（scene_01 起）。
std::string next_scene_id(const ir::Project& project);

// 按 ActionType 生成带合理默认值的新节点；id 由 scene 决定。
ir::Node make_node(ir::ActionType type, const ir::Scene& scene, float editor_x, float editor_y);

// 新增指令的插入位置：跳过节点尾部已有的"收口指令"（结束/跳转/条件/选项）。
// 直接 append 会让新指令排在 End/Jump 之后，运行时永远执行不到——这是
// "给节点加个背景却没生效"的典型原因。
std::size_t action_append_position(const ir::Node& node);

// ---- 剧本快速录入（大量对话工作流，第 3 档核心）----
// 把作者粘贴的剧本文本解析成一条条 Say 数据，供批量生成节点用。
//
// 每行格式：`角色：台词` 或 `角色:台词`（中英文冒号都认）。允许：
//   - 空行 / 纯空白行：跳过
//   - `#` 开头：注释，跳过
//   - 无冒号的行：整行当作旁白（speaker 为空），仍生成一条 Say
// 解析是纯函数：不碰 IR、不发命令，只产出数据；批量生成节点由调用方走命令总线。
struct ParsedLine {
    std::string speaker; // 说话人显示名（旁白为空）
    std::string text;    // 台词正文
};

// 解析多行剧本文本，跳过空行与注释，返回有效的 Say 条目列表。
std::vector<ParsedLine> parse_script_lines(const std::string& script);

} // namespace gal::editor::core
