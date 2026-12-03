#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/panel/panel.h"
#include "gal/editor/ui_imgui/node_link_edit.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gal::editor::ui_imgui {

// ---- 视口裁剪（纯几何，可单测，不依赖 ImGui）----
// 节点图大量对话 = 一个场景几百个节点，若全量绘制，帧率随节点数线性下降，而绝大多数
// draw call 画在屏幕外被 clip 白扔。这里判断"节点矩形是否落在画布可视区内（带边距）"，
// 只用于裁"纯绘制"（节点本体 + 出边）；命中/框选/端口交互不走它，保证视口外节点仍可选中。
//
// 坐标口径：rect / canvas 都是屏幕像素（node_rect 已按 origin+(world+pan)*zoom 换算）。
// margin 是世界单位边距（约 2~3 个节点），随 zoom 收放，避免缩放/平移到边缘时半露节点闪断。
struct ViewportRect {
    float min_x = 0.0f, min_y = 0.0f;
    float max_x = 0.0f, max_y = 0.0f;
};

constexpr float kCullMargin = 1024.0f; // 世界单位边距

inline bool rect_intersects_viewport(float rect_min_x, float rect_min_y,
                                     float rect_max_x, float rect_max_y,
                                     const ViewportRect& vp,
                                     float margin = kCullMargin) {
    return rect_max_x >= vp.min_x - margin && rect_min_x <= vp.max_x + margin &&
           rect_max_y >= vp.min_y - margin && rect_min_y <= vp.max_y + margin;
}

// 节点图面板：用 ImGui DrawList 在 InvisibleButton 捕获的区域内自绘场景节点与连线。
//
// 数据是唯一权威源：面板只持有 Project*，不缓存任何节点数据。
// 拖拽节点时位移暂存于临时变量，鼠标释放时通过 MoveNodeCommand 写回 IR（可撤销）。
// 选中语义：按 node_id（scene_id + node_id）选中与比对，走 core::select_node /
// core::selected_node_id，与工程树 / 校验面板 / Inspector / 剧情编辑同一口径。
// 不再用"下标派生的 EntityId"判定选中态——下标在节点增删 / 撤销后会漂移，
// 按 node_id 比对才能保证选中框稳定套在同一个节点上。
class NodeGraphPanel : public panel::Panel {
public:
    explicit NodeGraphPanel(gal::ir::Project* project);

    panel::PanelId id() const override { return panel::PanelId::NodeGraph; }
    std::string_view title() const override { return "节点图"; }

    void draw(core::AppContext& context) override;

    // "从此节点开始运行"：由 app 层注入（进入游戏模式并从该节点开始）。
    void set_run_from_node(std::function<void(const std::string&, const std::string&)> callback) {
        run_from_node_ = std::move(callback);
    }

    // 请求把视图聚焦到某个节点（工程树双击、校验面板定位时用）。
    void request_focus(std::size_t node_index) { focus_request_ = static_cast<int>(node_index) + 1; }

    // 双击进入子层：把视图聚焦到 parent == current_parent_id_ 的那些节点。
    // 传空串表示回到顶层。供工程树等外部入口复用。
    void enter_level(const std::string& parent_id);

    // ---- Action 视图（双击节点钻入：把该节点的 Action 序列显示成卡片）----
    // 双击节点 -> enter_action_view(node.id)：画布切到该节点的 Action 序列视图，
    // 每条 Action 渲染成一张卡片（类型色圆点 + 中文标签 + 参数摘要），按执行顺序排列，
    // 可点开看详情。Action 仍是节点内部数据（不变成真 IR 节点），运行时零影响。
    // action_view_node_id_ 为空串表示正常节点图；非空表示正在看该节点的 Action 视图。
    void enter_action_view(const std::string& node_id);
    void exit_action_view();
    // 截图冒烟用：直接展开某条 Action（沙箱无鼠标点不了盒子），验证内联编辑浮窗渲染。
    void set_action_view_expanded(int index) { action_view_expanded_ = index; }
    void draw_action_view(core::AppContext& context, gal::ir::Scene* scene);

    // 菜单 / 快捷键新增节点：放在当前视图中心，避免落在看不见的坐标上。
    void add_node_at_view_center(core::AppContext& context, gal::ir::ActionType type);

private:
    gal::ir::Scene* current_scene(const core::AppContext& context) const;

    gal::ir::Project* project_ = nullptr;
    std::function<void(const std::string&, const std::string&)> run_from_node_;

    // 待聚焦节点：EntityId（下标+1），0 表示无请求；处理完清零。
    int focus_request_ = 0;

    // 当前画布层级：空串 = 顶层，否则为父节点的 id。只影响显示/导航，不进 IR。
    // 进入子层时重置平移，回到父层保留原平移由简单起见也重置（避免停留在看不见的坐标）。
    std::string current_parent_id_;

    // Action 视图：非空表示正在钻入查看该节点 id 的 Action 序列（双击节点进入）。
    // 纯编辑器视图状态，不进 IR；空串表示正常节点图。展开详情的下标单独记。
    std::string action_view_node_id_;
    int action_view_expanded_ = -1;   // Action 视图里展开详情的卡片下标，-1 = 全部收起
    // 内联编辑的待提交缓存：InputText 直接写 IR，失焦时按「激活时记下的旧值」派发命令，
    // 保证撤销能回到编辑前的值（与剧情编辑面板同一套路）。键用 node.id/index/field 组合。
    std::map<std::string, std::string> action_edit_text_;
    std::map<std::string, double> action_edit_num_;
    // Action 视图画布的平移/缩放（横向流程布局，交互与节点图一致：滚轮缩放、拖拽平移）。
    // 复用 pan_x_/pan_y_/zoom_（进视图时重置），下面只存拖拽锚点。
    bool action_panning_ = false;         // 正在拖拽平移 Action 视图画布
    float action_pan_anchor_x_ = 0.0f;    // 拖拽起始鼠标 x（屏幕）
    float action_pan_anchor_y_ = 0.0f;    // 拖拽起始鼠标 y（屏幕）
    float action_pan_start_x_ = 0.0f;     // 拖拽起始的 pan_x_
    float action_pan_start_y_ = 0.0f;     // 拖拽起始的 pan_y_

    // 进入子层后请求把本层节点居中（下一帧画布尺寸已知时执行，处理完清零）。
    bool center_level_request_ = false;

    // 上一帧画布尺寸（世界坐标 <-> 屏幕坐标换算需要），用于"视图中心新增节点"。
    float canvas_w_ = 0.0f;
    float canvas_h_ = 0.0f;

    // 视图状态（纯 UI 状态，不进 IR）
    float pan_x_ = 0.0f;
    float pan_y_ = 0.0f;
    float zoom_ = 1.0f;

    // 节点拖拽：drag_node_ = 被抓住的节点在 scene->nodes 中的索引，-1 表示未拖拽；
    // drag_group_ 是本次拖拽实际移动的节点下标（单选时只有 1 个，多选时整组）。
    int drag_node_ = -1;
    float drag_off_x_ = 0.0f;
    float drag_off_y_ = 0.0f;
    std::vector<std::size_t> drag_group_;

    // ---- 框选（marquee）----
    // 在空白画布按住左键拖动时激活；起点 / 终点都是屏幕坐标。
    // 松开时按"节点矩形与框相交即选中"的规则落选区（部分压线也算，比完全包含友好）。
    bool marquee_active_ = false;
    float marquee_start_x_ = 0.0f;
    float marquee_start_y_ = 0.0f;
    float marquee_end_x_ = 0.0f;
    float marquee_end_y_ = 0.0f;

    // ---- 批量删除确认 ----
    // Del / 右键菜单触发；若待删节点还有别的节点跳转指向它们，先弹确认再执行。
    bool batch_delete_pending_ = false;
    std::vector<std::size_t> batch_delete_indices_; // 确认快照，防菜单跨帧期间场景变化
    int batch_delete_ref_count_ = 0;

    // 画布平移拖拽
    bool panning_ = false;

    // 右键手势双义：短按弹上下文菜单、长按/按住拖动平移画布。
    // right_maybe_pan_ = 右键已按下但还没判定（移动未超阈值）；一旦移动超过阈值即转
    // right_panning_ 进入平移并抑制本次菜单；若原地松开则当点击弹菜单。
    bool right_maybe_pan_ = false;
    bool right_panning_ = false;
    float right_drag_sq_ = 0.0f; // 右键按住期间的累计位移平方，区分"拖回原点才松手"与真点击

    // 右键菜单：记录按下位置，仅在"按下 -> 松开且几乎未移动"时视为有效点击
    bool right_pressed_ = false;
    float right_press_x_ = 0.0f;
    float right_press_y_ = 0.0f;

    // 右键点击时的上下文：-1 表示点在空白处，否则为 scene->nodes 中的索引
    int context_node_ = -1;
    float context_editor_x_ = 0.0f;
    float context_editor_y_ = 0.0f;

    // 删除确认：点击"删除此节点"后先在弹窗内显示引用警告，再执行删除
    bool confirm_delete_ = false;
    int delete_ref_count_ = 0;

    // ---- 连线编辑（画布拖拽建连）----
    // 拖拽中：link_dragging_ 表示当前有拖拽；记录源节点下标、源端口序号、方向与光标屏幕坐标。
    bool link_dragging_ = false;
    int link_drag_node_ = -1;        // 按下端口的节点下标，-1 表示无
    std::size_t link_drag_slot_ = 0; // 按下的输出口序号（从输入口发起时无意义）
    bool link_drag_from_input_ = false; // true = 从输入口反向拖到某个源节点
    float link_drag_mx_ = 0.0f;
    float link_drag_my_ = 0.0f;

    // 拖到目标上但存在多个出口（多选项 / 条件真假）时，先记住这次连线，
    // 在 PopClipRect 之后弹小菜单让作者挑"连到哪个口"。见 node_link_edit.h 的 PendingLink。
    std::optional<PendingLink> pending_link_;
    bool link_menu_opened_ = false; // 本帧已 OpenPopup，下一帧起 BeginPopup 才有效

    // ---- 搜索过滤 ----
    // 工具条搜索框：按 title / id 过滤当前层节点。命中的节点照常显示，未命中的淡化
    // （画布叠一层半透明遮罩）；回车在命中的节点间循环聚焦居中。纯 UI 状态，不进 IR。
    std::string search_query_;
    bool search_focus_ = false;     // 画布要跳到某个命中节点（focus + 选中）一次
    std::string search_focus_node_; // 待聚焦的命中节点 id，处理完清空
    std::size_t search_match_count_ = 0; // 当前查询下的命中节点数（工具条展示 + 回车循环用）
    std::size_t search_index_ = 0;       // 回车循环到第几个命中节点
    std::size_t search_query_hash_ = 0;  // 查询串简单哈希：变了就把循环游标归零

    // ---- 改已有连线的目标端（拖箭头换目标）----
    // 按住已有连线的尾端（画在目标节点输入口上的箭头）拖动时激活。固定端落在源节点
    // 的输出口，松手落点决定新目标；写回复用 dispatch_node_link_target（幂等：目标相同
    // 不入历史）。old_target_ 记住原目标：同一源可能有多个出口都指向它，松手时只让作者
    // 在"这些出口"里挑改哪个。
    bool retarget_active_ = false;
    int retarget_src_ = -1;         // 被改连线的源节点下标
    std::string retarget_old_target_; // 连线原来的目标节点 id（决定松手后列哪些出口）
    std::size_t retarget_grab_slot_ = 0; // 被抓起的那条出口（临时线的固定端落在它的输出口）
    float retarget_mx_ = 0.0f;      // 跟随光标的临时端点（屏幕坐标）
    float retarget_my_ = 0.0f;
    bool retarget_menu_opened_ = false; // 本帧已 OpenPopup，下一帧起 BeginPopup 才有效
    // 松手落在目标上、且源节点有多个出口都指向原目标时挂起：弹菜单让作者挑改哪个出口。
    // 两个出口指向不同目标时只有这一个是原目标的，直接改、不弹菜单。
    bool retarget_menu_pending_ = false;
    int retarget_dst_ = -1;         // 挂起改目标的落点节点下标（配合 retarget_menu_pending_）

    // ---- 剧本导入（大量对话工作流，第 3 档）----
    // 粘贴 `角色：台词` 文本，解析成 Say 节点批量生成。纯 UI 状态，不进 IR：
    // script_text_ 是输入框缓冲（跨帧保留，关闭弹窗不清）。
    bool script_import_open_ = false;      // 弹窗是否打开（配合 OpenPopup/BeginPopupModal）
    std::string script_text_;              // 剧本输入缓冲
    bool script_import_into_group_ = true; // 生成的节点是否归入一个新建的组

    // 批量生成 Say 节点 + 顺序 Jump 连线 + 可选归入新组。成员函数：需要读视图状态
    // （canvas_w_/zoom_/pan_）、当前层（current_parent_id_）与导入选项（上面三个）。
    void import_script_nodes(core::AppContext& context,
                             const std::vector<core::ParsedLine>& lines);
};

} // namespace gal::editor::ui_imgui
