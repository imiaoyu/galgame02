#include "gal/editor/ui_imgui/node_graph_panel.h"

#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/node_commands.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/ui_imgui/node_link_edit.h"
#include "gal/ir/references.h"
#include "gal/util/action_meta.h"
#include "gal/util/color_util.h"

#include "imgui.h"
#include "imgui_stdlib.h"   // ImGui::InputText 的 std::string 重载（Action 视图内联编辑用）

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <tuple>
#include <unordered_set>
#include <utility>

namespace gal::editor::ui_imgui {
namespace {

constexpr float kNodeWidth = 200.0f;
constexpr float kNodeHeight = 64.0f;
constexpr float kTitleHeight = 24.0f;
constexpr float kZoomMin = 0.4f;
constexpr float kZoomMax = 2.0f;

constexpr const char* kContextPopup = "node_graph_context_menu";
constexpr const char* kNewNodePopup = "node_graph_new_node_menu";
constexpr const char* kLinkTargetPopup = "node_graph_link_target_menu";
constexpr const char* kRetargetPopup = "node_graph_retarget_menu";
constexpr const char* kScriptImportPopup = "node_graph_script_import";

// 危险操作统一用红色文字提示（不依赖主题，保证"删除"始终醒目）。
const ImVec4 kDangerColor(1.0f, 0.40f, 0.40f, 1.0f);

// 搜索串的简单哈希：只用来判断"查询变了没"（变了就把回车循环游标归零），不作他用。
std::size_t search_query_hash(const std::string& query) {
    std::size_t hash = 1469598103934665603ull; // FNV-1a 偏移基数
    for (char c : query) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ull; // FNV-1a 素数
    }
    return hash;
}

// Theme 的 0xRRGGBBAA -> ImDrawList 的 IM_COL32，统一走 color_util。
ImU32 to_imgui_color(std::uint32_t rgba) {
    return gal::util::theme_to_imcol32(rgba);
}

// 把 ActionMeta 的类型色（0xRRGGBB）按 ratio 混入主题背景色 rgba（0xRRGGBBAA），
// 得到一个「带类型色倾向、但仍与背景协调」的节点底色。ratio=0 全背景，1 全类型色。
// Action 视图用它把节点本体染成类型色，替代原先的左侧色条。
ImU32 blend_type_color(int type_hex, std::uint32_t bg_rgba, float ratio) {
    const int tr = (type_hex >> 16) & 0xFF;
    const int tg = (type_hex >> 8) & 0xFF;
    const int tb = type_hex & 0xFF;
    const int br = static_cast<int>((bg_rgba >> 24) & 0xFFu);
    const int bg = static_cast<int>((bg_rgba >> 16) & 0xFFu);
    const int bb = static_cast<int>((bg_rgba >> 8) & 0xFFu);
    const auto mix = [ratio](int a, int b) {
        return static_cast<int>(a + (b - a) * ratio);
    };
    return gal::util::rgb_to_imcol32(mix(br, tr), mix(bg, tg), mix(bb, tb), 255);
}

// 把一条 Action 转成一行参数摘要（Action 视图卡片副标题用）。按类型取最有辨识度的字段，
// 长文本截断，避免卡片被一句对白撑爆。纯展示，不改 IR。
std::string action_summary(const gal::ir::Action& a) {
    using gal::ir::ActionType;
    std::string s;
    switch (a.type) {
        case ActionType::Say: {
            if (!a.speaker.empty()) s += a.speaker + "：";
            s += a.text;
            break;
        }
        case ActionType::Choice: {
            s += std::to_string(a.choices.size()) + " 项：";
            for (std::size_t i = 0; i < a.choices.size(); ++i) {
                if (i > 0) s += " / ";
                s += a.choices[i].text;
            }
            break;
        }
        case ActionType::Jump:
            s += "→ " + a.target_node;
            break;
        case ActionType::SetVariable:
            s += a.variable_name + " = " + a.variable_value;
            break;
        case ActionType::Condition:
            s += a.expression + " ? " + (a.true_node.empty() ? "(空)" : a.true_node)
               + " : " + (a.false_node.empty() ? "(空)" : a.false_node);
            break;
        case ActionType::Background:
            s += a.resource_id;
            break;
        case ActionType::Sprite: {
            if (a.resource_id.empty()) { s += "隐藏"; break; }
            if (!a.slot.empty()) s += a.slot + " ← ";
            s += a.resource_id;
            break;
        }
        case ActionType::Audio:
            s += a.audio_channel + " " + a.audio_op + " " + a.resource_id;
            break;
        case ActionType::Wait:
            s += std::to_string(static_cast<int>(a.duration_ms)) + " ms";
            break;
        case ActionType::End:
            s += "结束当前节点";
            break;
    }
    // 截断过长摘要（对白/选项文本可能很长），卡片副标题只留一行。
    if (s.size() > 48) s = s.substr(0, 48) + "…";
    return s;
}

// 引用类别 -> 连线颜色。业务语义只由 ir::for_each_node_ref 决定，这里只挑颜色。
ImU32 link_color(const gal::ui::Theme& theme, gal::ir::NodeRefKind kind) {
    switch (kind) {
        case gal::ir::NodeRefKind::Jump:
            return to_imgui_color(theme.color(gal::ui::ThemeColor::LinkDefault));
        case gal::ir::NodeRefKind::BranchTrue:
            return to_imgui_color(theme.color(gal::ui::ThemeColor::SuccessFg));
        case gal::ir::NodeRefKind::BranchFalse:
            return to_imgui_color(theme.color(gal::ui::ThemeColor::DangerFg));
        case gal::ir::NodeRefKind::Choice:
            return to_imgui_color(theme.color(gal::ui::ThemeColor::InfoFg));
    }
    return to_imgui_color(theme.color(gal::ui::ThemeColor::LinkDefault));
}

void dispatch_add_node(gal::ir::Scene* scene, core::AppContext& context, gal::ir::ActionType type,
                       float editor_x, float editor_y,
                       const std::string& parent_id = std::string()) {
    if (scene == nullptr) return;
    gal::ir::Node node = core::make_node(type, *scene, editor_x, editor_y);
    // 新节点落在当前画布层级下：顶层建顶层节点，子层建该层的子节点。
    node.parent_id = parent_id;
    context.commands.dispatch(std::make_unique<core::AddNodeCommand>(scene, std::move(node),
                                                                    &context.selection));
}

void dispatch_duplicate_node(gal::ir::Scene& scene, std::size_t index, core::AppContext& context) {
    if (index >= scene.nodes.size()) return;
    gal::ir::Node copy = scene.nodes[index];
    copy.id = core::next_node_id(scene);
    copy.title += " 副本";
    copy.editor_x += 48.0f;
    copy.editor_y += 48.0f;
    context.commands.dispatch(std::make_unique<core::AddNodeCommand>(&scene, std::move(copy),
                                                                    &context.selection));
}

// 选区 -> 当前场景节点 id 集合（成组 / 批量操作 / 绘制选中态共用）。
// 按 node_id 反查而不是直接信任 EntityId：即使选区存的是旧下标，也只会命中
// "现在仍然存在的那些节点"，不会误操作到别的节点上。
// 这是"选区 EntityId -> node_id"的唯一实现，selected_node_indices 与 draw 的
// selected_ids 都走它，避免同一换算散落多处。
std::unordered_set<std::string> collect_selected_ids(const gal::ir::Scene& scene,
                                                      const core::AppContext& context) {
    std::unordered_set<std::string> ids;
    for (core::EntityId id : context.selection.ids()) {
        std::size_t index = 0;
        if (core::entity_to_node_index(id, &index) && index < scene.nodes.size()) {
            ids.insert(scene.nodes[index].id);
        }
    }
    return ids;
}

// 选区 -> 当前场景节点下标（成组等需要下标的批量操作用）。
std::vector<std::size_t> selected_node_indices(const gal::ir::Scene& scene,
                                                const core::AppContext& context) {
    const std::unordered_set<std::string> ids = collect_selected_ids(scene, context);
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
        if (ids.count(scene.nodes[i].id) != 0) out.push_back(i);
    }
    return out;
}

// 建一个"分组"容器节点（层级画布的抽屉把手，Say 空壳，落在 anchor 处），返回其 id。
// 成组与剧本导入共用——两处都需要"造一个组把一批节点收进去"。
// 识别新建组节点用"建前记录已有 id、建后 diff 出新增 id"：比按 title=="分组" 反查可靠，
// 场景里可能本来就有同名节点。注意 AddNodeCommand 会把选区切到组节点，调用方若需保留
// 原选区（如成组后仍高亮组员）须自行恢复。
std::string create_group_node(gal::ir::Scene& scene, core::AppContext& context,
                              const std::string& parent_id, const ImVec2& anchor) {
    std::unordered_set<std::string> before_ids;
    for (const gal::ir::Node& n : scene.nodes) before_ids.insert(n.id);

    gal::ir::Node group = core::make_node(gal::ir::ActionType::Say, scene,
                                          anchor.x, anchor.y);
    group.title = "分组";
    group.parent_id = parent_id;
    context.commands.dispatch(std::make_unique<core::AddNodeCommand>(&scene, std::move(group),
                                                                    &context.selection));

    for (const gal::ir::Node& n : scene.nodes) {
        if (before_ids.count(n.id) == 0) return n.id; // diff 出新建的组节点
    }
    return std::string(); // 建组命令没生效（理论上不发生）
}

// 新增节点菜单：直接遍历 action_meta，新增 ActionType 时这里自动跟上。
// parent_id 决定新节点落在哪个画布层级（顶层画布传空串，子层传当前父节点 id）。
void draw_new_node_items(gal::ir::Scene* scene, core::AppContext& context,
                         float editor_x, float editor_y, const std::string& parent_id) {
    for (const gal::ir::ActionMetaEntry& entry : gal::ir::kActionMeta) {
        if (ImGui::MenuItem(entry.label_zh)) {
            dispatch_add_node(scene, context, entry.type, editor_x, editor_y, parent_id);
        }
    }
}

// 把一条已确定的连线写回 IR：语义（写哪个字段）由 NodeOutPort 决定，
// 落地走 SetActionFieldCommand / SetChoiceFieldCommand，经 CommandBus 可撤销。
void commit_node_link(core::AppContext& context, gal::ir::Scene& scene, int src, int dst,
                      const gal::editor::ui_imgui::NodeOutPort& slot) {
    if (src < 0 || dst < 0 || src == dst) return;
    if (static_cast<std::size_t>(dst) >= scene.nodes.size()) return;
    gal::editor::ui_imgui::dispatch_node_link_target(
        context.commands, &scene, scene.nodes[static_cast<std::size_t>(src)].id, slot,
        scene.nodes[static_cast<std::size_t>(dst)].id);
}

// 源节点没有可跳转指令（纯 Say 等）时：自动补一条默认 Jump 再连到目标。
// 分两步走命令——先 AppendActionCommand 插入空 Jump（插在收口指令之前，运行时才执行得到），
// 再 SetActionFieldCommand 写 target_node。两步都可撤销；连撤销会一并删掉这条 Jump。
void append_jump_and_link(core::AppContext& context, gal::ir::Scene& scene, std::size_t src,
                          std::size_t dst) {
    if (src >= scene.nodes.size() || dst >= scene.nodes.size() || src == dst) return;
    const gal::ir::Node& node = scene.nodes[src];
    gal::ir::Action jump = gal::editor::ui_imgui::auto_append_jump_action();
    const std::size_t pos = core::action_append_position(node);
    const std::string node_id = node.id;
    if (!context.commands.dispatch(
            std::make_unique<core::AppendActionCommand>(&scene, node_id, jump, pos))) {
        return;
    }
    gal::editor::ui_imgui::NodeOutPort slot;
    slot.action_index = pos;
    slot.kind = gal::ir::NodeRefKind::Jump;
    gal::editor::ui_imgui::dispatch_node_link_target(
        context.commands, &scene, node_id, slot, scene.nodes[dst].id);
}

// 改已有连线的目标端：语义与新建连线完全一致，落地走 dispatch_node_link_target（幂等——
// 目标与现状相同 / 源出口定位越界时不入历史，返回 false），经 CommandBus 可撤销。
bool commit_retarget(core::AppContext& context, gal::ir::Scene& scene, int src,
                     const gal::editor::ui_imgui::NodeOutPort& slot, int dst) {
    if (src < 0 || dst < 0 || src == dst) return false;
    if (static_cast<std::size_t>(dst) >= scene.nodes.size()) return false;
    return gal::editor::ui_imgui::dispatch_node_link_target(
        context.commands, &scene, scene.nodes[static_cast<std::size_t>(src)].id, slot,
        scene.nodes[static_cast<std::size_t>(dst)].id);
}

} // namespace

NodeGraphPanel::NodeGraphPanel(gal::ir::Project* project) : project_(project) {}

gal::ir::Scene* NodeGraphPanel::current_scene(const core::AppContext& context) const {
    if (project_ == nullptr) return nullptr;
    return core::active_scene(*project_, context);
}

void NodeGraphPanel::enter_level(const std::string& parent_id) {
    // 切换画布层级：清掉平移 / 缩放 / 选区 / 拖拽残留，让新层级从居中干净开始。
    current_parent_id_ = parent_id;
    pan_x_ = 0.0f;
    pan_y_ = 0.0f;
    zoom_ = 1.0f;
    drag_node_ = -1;
    drag_group_.clear();
    marquee_active_ = false;
    context_node_ = -1;
    focus_request_ = 0;
    // 换层级清掉搜索与改目标残留：命中集合是按旧层算的，留着会淡化错节点。
    search_query_.clear();
    search_focus_ = false;
    search_focus_node_.clear();
    search_match_count_ = 0;
    search_index_ = 0;
    retarget_active_ = false;
    retarget_menu_pending_ = false;
    // 进层级后把视图居中：本层节点数通常很少，居中比沿用旧平移更直观。
    center_level_request_ = true;
}

void NodeGraphPanel::enter_action_view(const std::string& node_id) {
    // 钻入某节点的 Action 视图：记下节点 id，重置展开态与平移/缩放。纯编辑器视图切换，不改 IR。
    action_view_node_id_ = node_id;
    action_view_expanded_ = -1;
    pan_x_ = 0.0f;
    pan_y_ = 0.0f;
    zoom_ = 1.0f;
    action_panning_ = false;
    drag_node_ = -1;
    drag_group_.clear();
    marquee_active_ = false;
    context_node_ = -1;
    // 钻入 Action 视图同样清掉搜索与改目标残留（改目标依赖节点图画布的端口缓存）。
    search_query_.clear();
    search_focus_ = false;
    search_focus_node_.clear();
    search_match_count_ = 0;
    search_index_ = 0;
    retarget_active_ = false;
    retarget_menu_pending_ = false;
}

void NodeGraphPanel::exit_action_view() {
    // 退出 Action 视图回到节点图：清节点 id 与展开态即可，节点图沿用进入前的平移/缩放。
    action_view_node_id_.clear();
    action_view_expanded_ = -1;
}

void NodeGraphPanel::draw_action_view(core::AppContext& context, gal::ir::Scene* scene) {
    // 可变节点：内联编辑的 InputText 直接写 IR 字段，失焦时按旧值派发命令（可撤销）。
    gal::ir::Node* node = scene->find_node(action_view_node_id_);
    if (node == nullptr) { exit_action_view(); return; }
    const gal::ui::Theme& theme = context.theme;
    ImGuiIO& io = ImGui::GetIO();

    // ---- 顶部条：返回节点图 + 面包屑（场景 › 节点名 › Action 序列）----
    if (ImGui::SmallButton("← 返回节点图")) { exit_action_view(); return; }
    ImGui::SameLine();
    const char* scene_label = scene->title.empty() ? scene->id.c_str() : scene->title.c_str();
    ImGui::TextDisabled("%s  ›", scene_label);
    ImGui::SameLine();
    const char* node_label = node->title.empty() ? node->id.c_str() : node->title.c_str();
    ImGui::TextUnformatted(node_label);
    ImGui::SameLine();
    ImGui::TextDisabled("› Action 序列 (%zu)", node->actions.size());
    ImGui::SameLine();
    ImGui::TextDisabled("· 滚轮缩放 / 拖拽平移 / 点节点盒展开详情；编辑走右侧「剧情编辑」");
    ImGui::Separator();

    // ---- 横向节点流程画布：与节点图同一套交互（滚轮缩放 / 拖拽平移）----
    // 每条 Action 画成一个节点盒，横向排布，左端口入、右端口出，贝塞尔连线串联成执行流。
    // 坐标换算与节点图完全一致：screen = origin + (editor + pan) * zoom。
    const ImVec2 canvas_min = ImGui::GetCursorScreenPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 canvas_max(canvas_min.x + avail.x, canvas_min.y + avail.y);
    // 占满剩余区域的透明交互层：捕获滚轮/拖拽，避免点到下层面板。
    ImGui::InvisibleButton("##action_canvas", avail, ImGuiButtonFlags_MouseButtonMiddle);
    const bool canvas_hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(canvas_min, canvas_max,
                      to_imgui_color(theme.color(gal::ui::ThemeColor::NodeBg)));
    const ImVec2 origin = canvas_min;

    // 滚轮缩放：以鼠标所在点为锚点，缩放前后该点保持不动（与节点图一致）。
    if (canvas_hovered && io.MouseWheel != 0.0f) {
        const float old_zoom = zoom_;
        zoom_ = std::clamp(zoom_ * (io.MouseWheel > 0.0f ? 1.1f : 1.0f / 1.1f), 0.4f, 2.0f);
        const ImVec2 mouse_in(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
        pan_x_ += mouse_in.x / zoom_ - mouse_in.x / old_zoom;
        pan_y_ += mouse_in.y / zoom_ - mouse_in.y / old_zoom;
    }
    if (node->actions.empty()) {
        dl->AddText(ImVec2(canvas_min.x + 20.0f, canvas_min.y + 20.0f),
                    to_imgui_color(theme.color(gal::ui::ThemeColor::TextSecondary)),
                    "这个节点还没有任何 Action。在右侧「剧情编辑」面板为它添加指令。");
        return;
    }

    // ---- 盒子布局：横向排布，蛇形换行（一行排满折到下一行，行内方向交替）----
    // 只预存每条 Action 的【世界坐标】(ex, ey, h)；屏幕矩形由 act_box(i) 按实时 pan/zoom
    // 换算（与节点图 node_rect 同套路），这样交互先更新 pan、绘制立刻用新值，无延迟。
    constexpr float kActW = 200.0f;          // 盒宽（世界坐标，与 kNodeWidth 同量级）
    constexpr float kActH = 64.0f;           // 盒高（收起）
    constexpr float kActGapX = 70.0f;        // 盒间水平间距（留给贝塞尔连线）
    constexpr float kActGapY = 40.0f;        // 行间垂直间距
    const float per_row = std::max<std::size_t>(
        1, static_cast<std::size_t>((avail.x / zoom_ - kActW) / (kActW + kActGapX)) + 1);

    // 某条 Action 有几个分支出口（跳转 1 / 条件真假 2 / 选项 N），用于在盒子下方预留标签空间。
    const auto branch_count = [](const gal::ir::Action& a) -> int {
        switch (a.type) {
            case gal::ir::ActionType::Jump: return a.target_node.empty() ? 0 : 1;
            case gal::ir::ActionType::Condition: {
                int n = 0;
                if (!a.true_node.empty()) ++n;
                if (!a.false_node.empty()) ++n;
                return n;
            }
            case gal::ir::ActionType::Choice: return static_cast<int>(a.choices.size());
            default: return 0;
        }
    };
    constexpr float kBranchChipH = 18.0f;    // 每个分支标签占的高度（世界坐标）
    struct ActWorld {
        float ex, ey;
        float h;        // 盒子内容高（不含分支标签）
        float h_total;  // 内容高 + 分支标签高（用于行距布局，避免分支标签压到下一行）
    };
    struct ActRect { ImVec2 mn, mx, in_port, out_port; };  // 屏幕矩形（仅内容区）+ 左入/右出端口
    std::vector<ActWorld> worlds;
    worlds.reserve(node->actions.size());
    {
        std::size_t row = 0, col = 0;
        for (std::size_t i = 0; i < node->actions.size(); ++i) {
            const bool expanded = (action_view_expanded_ == static_cast<int>(i));
            const float content_h = expanded ? kActH + 40.0f : kActH;
            const float branch_extra =
                static_cast<float>(branch_count(node->actions[i])) * kBranchChipH;
            // 布局：全部左→右排布（不做蛇形反向）。
            // 之前用蛇形（偶数行左→右、奇数行右→左）想让连线不穿盒子，但序号按执行下标
            // i+1 标注，与蛇形的视觉位置重排必然打架——截图里出现「1 2 4 3 5」配上
            // 「2→4→3→5」连线，序号误导执行流向。改为统一左→右后：视觉位置 = 执行顺序 =
            // 序号，三者一致；折行时连线从本行右端绕到下一行左端（标准流程图画法）。
            // kActOriginX：整组内容相对画布左缘的初始边距。col=0 不贴画布 x=0，否则第一张
            // 卡片的左侧圆角/边框会被画布左边缘裁掉（截图里标题被削成半个字）。
            constexpr float kActOriginX = 30.0f;
            const float ex = kActOriginX + col * (kActW + kActGapX);
            const float ey = row * (kActH + kActGapY);
            worlds.push_back({ex, ey, content_h, content_h + branch_extra});
            ++col;
            if (col >= per_row) { col = 0; ++row; }
        }
    }
    // 世界坐标 -> 屏幕矩形（读取实时 pan/zoom，与节点图 node_rect 同套路）。
    const auto act_box = [&](std::size_t i) -> ActRect {
        const ActWorld& w = worlds[i];
        const ImVec2 mn(origin.x + (w.ex + pan_x_) * zoom_, origin.y + (w.ey + pan_y_) * zoom_);
        const ImVec2 mx(mn.x + kActW * zoom_, mn.y + w.h * zoom_);
        const float cy = (mn.y + mx.y) * 0.5f;
        return {mn, mx, ImVec2(mn.x, cy), ImVec2(mx.x, cy)};  // 入口左中 / 出口右中
    };

    // 滚轮缩放：以鼠标所在点为锚点，缩放前后该点保持不动（与节点图一致）。
    if (canvas_hovered && io.MouseWheel != 0.0f) {
        const float old_zoom = zoom_;
        zoom_ = std::clamp(zoom_ * (io.MouseWheel > 0.0f ? 1.1f : 1.0f / 1.1f), 0.4f, 2.0f);
        const ImVec2 mouse_in(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
        pan_x_ += mouse_in.x / zoom_ - mouse_in.x / old_zoom;
        pan_y_ += mouse_in.y / zoom_ - mouse_in.y / old_zoom;
    }
    // 命中测试：鼠标是否落在某个盒子上（用当前 pan/zoom），返回下标，没有返回 -1。
    const auto hit_box = [&](const ImVec2& m) -> int {
        for (std::size_t i = 0; i < worlds.size(); ++i) {
            const auto b = act_box(i);
            if (m.x >= b.mn.x && m.x <= b.mx.x && m.y >= b.mn.y && m.y <= b.mx.y) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    // 拖拽平移：中键拖任意处，或左键拖空白处（左键点在盒子上是展开，不平移）。
    if (canvas_hovered &&
        (ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
         (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && hit_box(io.MousePos) < 0))) {
        action_panning_ = true;
        action_pan_anchor_x_ = io.MousePos.x;
        action_pan_anchor_y_ = io.MousePos.y;
        action_pan_start_x_ = pan_x_;
        action_pan_start_y_ = pan_y_;
    }
    if (action_panning_ &&
        (ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
         ImGui::IsMouseDown(ImGuiMouseButton_Left))) {
        pan_x_ = action_pan_start_x_ + (io.MousePos.x - action_pan_anchor_x_) / zoom_;
        pan_y_ = action_pan_start_y_ + (io.MousePos.y - action_pan_anchor_y_) / zoom_;
    } else {
        action_panning_ = false;
    }
    // 点击展开：左键刚松开、几乎没移动（非拖拽）、且落在盒子上。
    if (canvas_hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        const float dx = io.MousePos.x - action_pan_anchor_x_;
        const float dy = io.MousePos.y - action_pan_anchor_y_;
        const int hit = hit_box(io.MousePos);
        if (dx * dx + dy * dy <= 25.0f && hit >= 0) {
            action_view_expanded_ = (action_view_expanded_ == hit) ? -1 : hit;
        }
    }

    const ImU32 text_color = to_imgui_color(theme.color(gal::ui::ThemeColor::TextPrimary));
    const ImU32 text_secondary = to_imgui_color(theme.color(gal::ui::ThemeColor::TextSecondary));
    const ImU32 port_color = to_imgui_color(theme.color(gal::ui::ThemeColor::TextTertiary));
    const ImU32 link_col = to_imgui_color(theme.color(gal::ui::ThemeColor::LinkDefault));

    // 连线：相邻 Action「左盒出口 → 右盒入口」贝塞尔（蛇形换行时跨行也能连）。
    // 连线颜色体现分支语义：跳转=灰、选项=蓝、条件=绿（真分支色），其余用默认连线色——
    // 与节点图 link_color 同一套口径，让作者一眼看出这一步之后是顺序执行还是分支跳转。
    const auto link_color_for = [&](const gal::ir::Action& a) -> ImU32 {
        switch (a.type) {
            case gal::ir::ActionType::Jump:     return link_color(theme, gal::ir::NodeRefKind::Jump);
            case gal::ir::ActionType::Choice:   return link_color(theme, gal::ir::NodeRefKind::Choice);
            case gal::ir::ActionType::Condition:return link_color(theme, gal::ir::NodeRefKind::BranchTrue);
            default:                            return link_col;
        }
    };
    const auto draw_link = [&](const ImVec2& p1, const ImVec2& p2, ImU32 col) {
        const float dx = std::clamp(std::fabs(p2.x - p1.x) * 0.5f, 20.0f * zoom_, 80.0f * zoom_);
        dl->AddBezierCubic(p1, ImVec2(p1.x + dx, p1.y),
                           ImVec2(p2.x - dx, p2.y), p2, col, 2.0f * zoom_);
        const float a = 6.0f * zoom_;
        dl->AddTriangleFilled(p2, ImVec2(p2.x - a, p2.y - a * 0.6f),
                              ImVec2(p2.x - a, p2.y + a * 0.6f), col);
    };
    for (std::size_t i = 0; i + 1 < worlds.size(); ++i) {
        // 连线颜色取「源 Action」的分支语义：跳转/选项/条件各用其分支色，其余默认。
        draw_link(act_box(i).out_port, act_box(i + 1).in_port,
                  link_color_for(node->actions[i]));
    }

    // 盒子本体（先画连线，盒子覆盖其上）。
    for (std::size_t i = 0; i < node->actions.size(); ++i) {
        const gal::ir::Action& a = node->actions[i];
        const gal::ir::ActionMetaEntry& meta = gal::ir::action_meta(a.type);
        const bool expanded = (action_view_expanded_ == static_cast<int>(i));
        const auto b = act_box(i);
        const float zoom = zoom_;
        const float pad = 8.0f * zoom;
        const float rounding = 8.0f * zoom;
        const float title_h = (ImGui::GetTextLineHeight() + 10.0f) * zoom;

        const ImU32 border = expanded
            ? to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary))
            : to_imgui_color(theme.color(gal::ui::ThemeColor::NodeBorder));
        // 本体底色：把 Action 类型色混入 NodeBg（取代原左侧色条），一眼区分动作类型。
        // 标题栏用更高比例的类型色（更饱和），本体用较低比例（保证摘要文字可读）。
        const ImU32 body_bg = blend_type_color(meta.color_hex,
            theme.color(gal::ui::ThemeColor::NodeBg), 0.22f);
        const ImU32 title_bg = blend_type_color(meta.color_hex,
            theme.color(gal::ui::ThemeColor::BgRaised), 0.40f);
        dl->AddRectFilled(b.mn, b.mx, body_bg, rounding);
        dl->AddRectFilled(b.mn, ImVec2(b.mx.x, b.mn.y + title_h),
                          title_bg, rounding, ImDrawFlags_RoundTop);
        dl->AddRect(b.mn, b.mx, border, rounding, 0, expanded ? 2.5f * zoom : 1.5f * zoom);
        dl->AddLine(ImVec2(b.mn.x, b.mn.y + title_h),
                    ImVec2(b.mx.x, b.mn.y + title_h), border, 1.0f);

        // 标题栏：序号 + 类型中文标签。
        // 卡片内容裁剪：卡片宽固定 kActW，长摘要（如长对白）不加裁剪会横向溢出、
        // 与右侧相邻卡片文字叠在一起（截图 #1 缺陷）。PushClipRect 把内容限制在
        // 本卡片矩形内，超出部分自动截断，绝不外溢。标题文字纵向略高于 title_h 顶，
        // 故裁剪上沿外扩 4px 防标题被削顶；左右下沿贴卡片边，右沿内收 2px 露出边框。
        const ImVec2 cr_min(b.mn.x, b.mn.y - 4.0f * zoom);
        const ImVec2 cr_max(b.mx.x - 2.0f * zoom, b.mx.y);
        dl->PushClipRect(cr_min, cr_max, true);
        char head[64];
        std::snprintf(head, sizeof(head), "%zu. %s", i + 1, meta.label_zh);
        const float fs = ImGui::GetFontSize() * zoom;
        dl->AddText(ImGui::GetFont(), fs,
                    ImVec2(b.mn.x + pad, b.mn.y + (title_h - fs) * 0.5f), text_color, head);

        // 本体：参数摘要（收起）；展开再补两行关键明细（只读，完整编辑走剧情编辑面板）。
        const float body_fs = ImGui::GetFontSize() * zoom * 0.9f;
        const ImVec2 body0(b.mn.x + pad, b.mn.y + title_h + 4.0f * zoom);
        dl->AddText(ImGui::GetFont(), body_fs, body0, text_secondary,
                    action_summary(a).c_str());
        if (expanded) {
            std::string d1, d2;
            switch (a.type) {
                case gal::ir::ActionType::Say:
                    d1 = "说话人: " + (a.speaker.empty() ? std::string("(无)") : a.speaker);
                    d2 = "语音: " + (a.voice.empty() ? std::string("(无)") : a.voice);
                    break;
                case gal::ir::ActionType::Jump:
                    d1 = "目标节点: " + a.target_node; break;
                case gal::ir::ActionType::Background:
                case gal::ir::ActionType::Sprite:
                case gal::ir::ActionType::Audio:
                    d1 = "资源 id: " + (a.resource_id.empty() ? std::string("(无)") : a.resource_id);
                    d2 = a.slot.empty() ? std::string() : ("槽位: " + a.slot);
                    break;
                case gal::ir::ActionType::SetVariable:
                    d1 = "变量: " + a.variable_name; d2 = "值: " + a.variable_value; break;
                case gal::ir::ActionType::Condition:
                    d1 = "表达式: " + a.expression;
                    d2 = "真→" + a.true_node + "  假→" + a.false_node; break;
                case gal::ir::ActionType::Wait:
                    d1 = "时长: " + std::to_string(static_cast<int>(a.duration_ms)) + " ms"; break;
                case gal::ir::ActionType::Choice:
                    d1 = "选项:";
                    for (const auto& c : a.choices) d1 += " " + c.text;
                    break;
                default: break;
            }
            const float lh = ImGui::GetTextLineHeightWithSpacing() * zoom;
            const ImVec2 dpos(b.mn.x + pad, body0.y + body_fs + 4.0f * zoom);
            if (!d1.empty()) dl->AddText(ImGui::GetFont(), body_fs, dpos, text_secondary,
                                         d1.c_str());
            if (!d2.empty()) dl->AddText(ImGui::GetFont(), body_fs,
                                         ImVec2(dpos.x, dpos.y + lh), text_secondary, d2.c_str());
        }

        // 端口圆点：入口（左）/ 出口（右），实心 + 描边，强调数据流向。
        dl->AddCircleFilled(b.in_port, 5.0f * zoom,
                            to_imgui_color(theme.color(gal::ui::ThemeColor::BgRaised)));
        dl->AddCircle(b.in_port, 5.0f * zoom, port_color, 0, 1.5f);
        dl->AddCircleFilled(b.out_port, 5.0f * zoom,
                            to_imgui_color(theme.color(gal::ui::ThemeColor::BgRaised)));
        dl->AddCircle(b.out_port, 5.0f * zoom, port_color, 0, 1.5f);

        // ---- 分支标签：跳转/选项/条件把去向画成彩色小标签，悬挂在盒子下方 ----
        // 配色与节点图 link_color 同口径（跳转灰 / 真绿 / 假红 / 选项蓝），让「这一步之后
        // 分几支、各去哪个节点」一眼可见。标签占盒子下方预留的分支空间，不压到下一行。
        const float chip_h = kBranchChipH * zoom;
        const float chip_fs = ImGui::GetFontSize() * zoom * 0.85f;
        float chip_y = b.mx.y + 3.0f * zoom;
        const float chip_x = b.mn.x + pad;
        const auto draw_branch_chip = [&](ImU32 col, const std::string& text) {
            const ImVec2 cmin(chip_x, chip_y);
            const ImVec2 cmax(chip_x + kActW * zoom - pad, chip_y + chip_h);
            dl->AddRectFilled(cmin, cmax, to_imgui_color(
                theme.color(gal::ui::ThemeColor::BgRaised)), 4.0f * zoom);
            // 左侧分支色小竖条 + 文字，颜色即分支语义。
            dl->AddRectFilled(cmin, ImVec2(cmin.x + 3.0f * zoom, cmax.y), col, 4.0f * zoom,
                              ImDrawFlags_RoundCornersLeft);
            dl->AddText(ImGui::GetFont(), chip_fs,
                        ImVec2(cmin.x + 8.0f * zoom, chip_y + (chip_h - chip_fs) * 0.5f),
                        text_secondary, text.c_str());
            chip_y += chip_h;
        };
        switch (a.type) {
            case gal::ir::ActionType::Jump:
                if (!a.target_node.empty()) {
                    draw_branch_chip(link_color(theme, gal::ir::NodeRefKind::Jump),
                                     "→ " + a.target_node);
                }
                break;
            case gal::ir::ActionType::Condition:
                if (!a.true_node.empty()) {
                    draw_branch_chip(link_color(theme, gal::ir::NodeRefKind::BranchTrue),
                                     "真 → " + a.true_node);
                }
                if (!a.false_node.empty()) {
                    draw_branch_chip(link_color(theme, gal::ir::NodeRefKind::BranchFalse),
                                     "假 → " + a.false_node);
                }
                break;
            case gal::ir::ActionType::Choice:
                for (std::size_t c = 0; c < a.choices.size(); ++c) {
                    const std::string& t = a.choices[c].target_node;
                    draw_branch_chip(link_color(theme, gal::ir::NodeRefKind::Choice),
                                     "选项" + std::to_string(c + 1) + " → " +
                                         (t.empty() ? std::string("(未连)") : t));
                }
                break;
            default: break;
        }
        dl->PopClipRect();
    }

    // ---- 内联编辑浮窗：展开某个 Action 时，在它旁边弹出编辑窗口 ----
    // 用普通 ImGui 窗口承载 InputText / InputDouble，走命令提交（可撤销），与右侧「剧情编辑」
    // 同一套机制；避开在缩放/平移画布里硬塞控件导致的点击与缩放冲突。点盒子即弹出，再点收起。
    if (action_view_expanded_ >= 0 &&
        action_view_expanded_ < static_cast<int>(node->actions.size())) {
        const std::size_t ei = static_cast<std::size_t>(action_view_expanded_);
        gal::ir::Action& ea = node->actions[ei];
        const gal::ir::ActionMetaEntry& emeta = gal::ir::action_meta(ea.type);
        const ActRect eb = act_box(ei);

        // 浮窗锚定在盒子右侧（超出画布右缘则改到左侧），跟随 pan/zoom 每帧重算。
        ImVec2 anchor(eb.mx.x + 12.0f * zoom_, eb.mn.y);
        if (anchor.x + 300.0f > canvas_max.x) anchor.x = eb.mn.x - 312.0f * zoom_;
        anchor.y = std::clamp(anchor.y, canvas_min.y, std::max(canvas_min.y, canvas_max.y - 200.0f));
        ImGui::SetNextWindowPos(anchor, ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(300.0f, 0.0f), ImGuiCond_Always);
        const char* etitle = node->title.empty() ? node->id.c_str() : node->title.c_str();
        char wtitle[128];
        std::snprintf(wtitle, sizeof(wtitle), "编辑 %zu. %s##action_edit", ei + 1, emeta.label_zh);
        ImGui::SetNextWindowBgAlpha(0.97f);
        if (ImGui::Begin(wtitle, nullptr, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoScrollbar |
                                           ImGuiWindowFlags_AlwaysAutoResize)) {
            ImGui::TextDisabled("节点 %s · Action #%zu", etitle, ei + 1);
            ImGui::Separator();

            // 提交辅助：InputText 直接写 IR，失焦时按「激活时记下的旧值」派发命令，保证可撤销。
            const auto edit_text = [&](const char* label, core::ActionField field,
                                       std::string* value) {
                const std::string key = node->id + "/" + std::to_string(ei) + "/" + label;
                ImGui::PushID(key.c_str());
                ImGui::TextUnformatted(label);
                const std::string before = *value;
                ImGui::InputText("##v", value);
                if (ImGui::IsItemActivated()) action_edit_text_[key] = before;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const auto it = action_edit_text_.find(key);
                    if (it != action_edit_text_.end()) {
                        const std::string after = *value;
                        if (after != it->second) {
                            *value = it->second;  // 先回滚，命令才能捕获正确旧值
                            context.commands.dispatch(
                                std::make_unique<core::SetActionFieldCommand>(
                                    scene, node->id, ei, field, after));
                        }
                        action_edit_text_.erase(it);
                    }
                }
                ImGui::PopID();
            };
            const auto edit_choice_text = [&](std::size_t ci, const char* label,
                                              core::ChoiceField field, std::string* value) {
                const std::string key = node->id + "/" + std::to_string(ei) + "/c" +
                                        std::to_string(ci) + "/" + label;
                ImGui::PushID(key.c_str());
                ImGui::TextUnformatted(label);
                const std::string before = *value;
                ImGui::InputText("##v", value);
                if (ImGui::IsItemActivated()) action_edit_text_[key] = before;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const auto it = action_edit_text_.find(key);
                    if (it != action_edit_text_.end()) {
                        const std::string after = *value;
                        if (after != it->second) {
                            *value = it->second;
                            context.commands.dispatch(
                                std::make_unique<core::SetChoiceFieldCommand>(
                                    scene, node->id, ei, ci, field, after));
                        }
                        action_edit_text_.erase(it);
                    }
                }
                ImGui::PopID();
            };
            const auto edit_num = [&](const char* label, core::NumberField field, double* value) {
                const std::string key = node->id + "/" + std::to_string(ei) + "/" + label;
                ImGui::PushID(key.c_str());
                ImGui::TextUnformatted(label);
                const double before = *value;
                ImGui::InputDouble("##v", value, 0.0, 0.0, "%.0f");
                if (ImGui::IsItemActivated()) action_edit_num_[key] = before;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const auto it = action_edit_num_.find(key);
                    if (it != action_edit_num_.end()) {
                        const double after = *value;
                        if (after != it->second) {
                            *value = it->second;
                            context.commands.dispatch(
                                std::make_unique<core::SetActionNumberCommand>(
                                    scene, node->id, ei, field, after));
                        }
                        action_edit_num_.erase(it);
                    }
                }
                ImGui::PopID();
            };

            // 按类型渲染可编辑字段。
            using gal::ir::ActionType;
            switch (ea.type) {
                case ActionType::Say:
                    edit_text("说话人", core::ActionField::Speaker, &ea.speaker);
                    edit_text("正文", core::ActionField::Text, &ea.text);
                    edit_text("语音", core::ActionField::Voice, &ea.voice);
                    break;
                case ActionType::Jump:
                    edit_text("目标节点", core::ActionField::TargetNode, &ea.target_node);
                    break;
                case ActionType::Background:
                    edit_text("资源 id", core::ActionField::ResourceId, &ea.resource_id);
                    break;
                case ActionType::Sprite:
                    edit_text("资源 id", core::ActionField::ResourceId, &ea.resource_id);
                    edit_text("槽位", core::ActionField::Slot, &ea.slot);
                    edit_num("淡入淡出(ms)", core::NumberField::FadeMs, &ea.fade_ms);
                    break;
                case ActionType::Audio:
                    edit_text("资源 id", core::ActionField::ResourceId, &ea.resource_id);
                    edit_text("通道", core::ActionField::AudioChannel, &ea.audio_channel);
                    edit_text("操作", core::ActionField::AudioOp, &ea.audio_op);
                    break;
                case ActionType::SetVariable:
                    edit_text("变量名", core::ActionField::VariableName, &ea.variable_name);
                    edit_text("值", core::ActionField::VariableValue, &ea.variable_value);
                    break;
                case ActionType::Condition:
                    edit_text("表达式", core::ActionField::Expression, &ea.expression);
                    edit_text("真→", core::ActionField::TrueNode, &ea.true_node);
                    edit_text("假→", core::ActionField::FalseNode, &ea.false_node);
                    break;
                case ActionType::Wait:
                    edit_num("时长(ms)", core::NumberField::DurationMs, &ea.duration_ms);
                    break;
                case ActionType::Choice:
                    for (std::size_t c = 0; c < ea.choices.size(); ++c) {
                        ImGui::TextDisabled("选项 %zu", c + 1);
                        edit_choice_text(c, "文本", core::ChoiceField::Text, &ea.choices[c].text);
                        edit_choice_text(c, "目标", core::ChoiceField::TargetNode,
                                         &ea.choices[c].target_node);
                        ImGui::Separator();
                    }
                    break;
                case ActionType::End:
                    ImGui::TextDisabled("（结束当前节点：无可编辑字段）");
                    break;
                default: break;
            }
            ImGui::Separator();
            if (ImGui::SmallButton("收起")) action_view_expanded_ = -1;
            ImGui::SameLine();
            ImGui::TextDisabled("改动可 Ctrl+Z 撤销");
        }
        ImGui::End();
    }
}

// Action 视图：鼠标是否点在某个 Action 盒子上（用于区分「点盒子展开」和「拖空白平移」）。
// 命中测试需要盒子矩形，已在 draw_action_view 内用 act_box() 内联完成，故这里不再单独实现。

void NodeGraphPanel::add_node_at_view_center(core::AppContext& context, gal::ir::ActionType type) {
    gal::ir::Scene* scene = current_scene(context);
    if (scene == nullptr) return;
    if (canvas_w_ <= 1.0f || canvas_h_ <= 1.0f) {
        dispatch_add_node(scene, context, type, 0.0f, 0.0f, current_parent_id_);
        return;
    }
    // 视图中心 -> 世界坐标：screen = origin + (editor + pan) * zoom
    const float editor_x = canvas_w_ * 0.5f / zoom_ - pan_x_ - kNodeWidth * 0.5f;
    const float editor_y = canvas_h_ * 0.5f / zoom_ - pan_y_ - kNodeHeight * 0.5f;
    dispatch_add_node(scene, context, type, editor_x, editor_y, current_parent_id_);
}

void NodeGraphPanel::draw(core::AppContext& context) {
    gal::ir::Scene* scene = current_scene(context);

    // ---- Action 视图分流：双击节点钻入后，画布改为渲染该节点的 Action 序列卡片 ----
    // 节点被删 / 撤销后 id 解析不到时自动退回节点图，避免停在悬空视图。
    if (!action_view_node_id_.empty()) {
        if (scene == nullptr || scene->find_node(action_view_node_id_) == nullptr) {
            exit_action_view();
        } else {
            draw_action_view(context, scene);
            return;
        }
    }

    // ---- 当前层级可见节点数：工具栏 / 空画布提示用 ----
    // 有效父节点沿 parent_id 链向上回溯：父节点暂时不存在（孤立层）或已到顶层时按顶层处理，
    // 保证父节点被删 / 撤销后其子孙不会凭空消失，而是回落到顶层画布可见。
    std::size_t visible_count = 0;
    if (scene != nullptr) {
        const auto eff_parent = [&](const gal::ir::Node& node) -> std::string {
            std::string parent = node.parent_id;
            int guard = 0;
            while (!parent.empty() && guard++ < 64) {
                const gal::ir::Node* p = scene->find_node(parent);
                if (p == nullptr) return std::string();
                parent = p->parent_id;
            }
            return parent;
        };
        for (const gal::ir::Node& node : scene->nodes) {
            if (eff_parent(node) == current_parent_id_) ++visible_count;
        }
    }

    // ---- 工具条：场景 / 新增 / 缩放 ----
    // 窄窗口自适应：按可用宽度决定是否换行，不写死像素。工具栏是纵向流式布局，
    // 画布紧随其后用 GetContentRegionAvail() 取剩余高度，多占一行只压缩画布。
    const float toolbar_w = ImGui::GetContentRegionAvail().x;
    float line_w = 0.0f;
    auto ensure_fit = [&](float item_w) {
        if (line_w > 0.0f && line_w + item_w > toolbar_w) {
            ImGui::NewLine();
            line_w = 0.0f;
        }
    };

    ImGui::AlignTextToFramePadding();
    if (scene != nullptr) {
        const char* scene_label = scene->title.empty() ? scene->id.c_str() : scene->title.c_str();
        const float title_w = ImGui::CalcTextSize(scene_label).x;
        ensure_fit(title_w);
        ImGui::TextUnformatted(scene_label);
        line_w += title_w;

        char count_buf[64];
        if (current_parent_id_.empty()) {
            std::snprintf(count_buf, sizeof(count_buf), "(%zu 个节点)", scene->nodes.size());
        } else {
            std::snprintf(count_buf, sizeof(count_buf), "(本层 %zu 个节点)", visible_count);
        }
        const float count_w = ImGui::CalcTextSize(count_buf).x;
        ensure_fit(count_w);
        ImGui::SameLine();
        ImGui::TextDisabled("%s", count_buf);
        line_w += count_w;

        // 面包屑导航：顶层 / 各级父节点，点击可跳回对应层级。当前层高亮为禁用文本。
        if (!current_parent_id_.empty()) {
            const float root_w = ImGui::CalcTextSize("顶层").x;
            ensure_fit(root_w);
            ImGui::SameLine();
            line_w += root_w;
            if (ImGui::SmallButton("顶层")) {
                enter_level(std::string());
            }
            // 收集从顶层到当前层的父节点 id 链（顶层在最前）。
            std::vector<std::string> chain;
            std::string walker = current_parent_id_;
            int guard = 0;
            while (!walker.empty() && guard++ < 64) {
                const gal::ir::Node* p = scene->find_node(walker);
                if (p == nullptr) break;
                chain.push_back(p->id);
                walker = p->parent_id;
            }
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
                const gal::ir::Node* p = scene->find_node(*it);
                const bool is_current = (*it == current_parent_id_);
                char crumb[96];
                const char* label = (p != nullptr && !p->title.empty()) ? p->title.c_str()
                                                                       : it->c_str();
                std::snprintf(crumb, sizeof(crumb), "%s%s", ">", label);
                const float crumb_w = ImGui::CalcTextSize(crumb).x;
                ensure_fit(crumb_w);
                ImGui::SameLine();
                line_w += crumb_w;
                if (is_current) {
                    ImGui::TextDisabled("%s", label);
                } else if (ImGui::SmallButton(crumb)) {
                    enter_level(*it);
                }
            }
        }
    } else {
        const char* empty_label = "没有可编辑的场景";
        const float empty_w = ImGui::CalcTextSize(empty_label).x;
        ensure_fit(empty_w);
        ImGui::TextDisabled("%s", empty_label);
        line_w += empty_w;
    }

    auto toolbar_button = [&](const char* label) -> bool {
        const float w = ImGui::CalcTextSize(label).x + ImGui::GetStyle().FramePadding.x * 2.0f;
        ensure_fit(w);
        ImGui::SameLine();
        line_w += w;
        return ImGui::Button(label);
    };

    if (toolbar_button("+ 新增节点")) ImGui::OpenPopup(kNewNodePopup);
    if (ImGui::BeginPopup(kNewNodePopup)) {
        draw_new_node_items(scene, context, 0.0f, 0.0f, current_parent_id_);
        ImGui::EndPopup();
    }

    if (toolbar_button("重置视图")) {
        pan_x_ = 0.0f;
        pan_y_ = 0.0f;
        zoom_ = 1.0f;
    }

    // ---- 成组（大量对话工作流，第 2 档）：把选中节点收进一个新建的组容器节点下 ----
    // 顶层画布只显示组节点，双击进子层才看到组员。组节点落在当前层（parent_id 跟随
    // current_parent_id_），两条命令（建组 + 改组员归属）各自入历史，可分别撤销。
    // 组容器用 Say 空节点：它只是层级画布的"抽屉把手"，运行时不被引用就不执行。
    const auto group_selected = [&](std::vector<std::size_t> members) {
        if (members.empty() || scene == nullptr) return;
        // 组员的世界包围盒中心：组节点落在组员中间，视觉上"包住"它们。
        float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
        bool first = true;
        for (std::size_t index : members) {
            if (index >= scene->nodes.size()) continue;
            const gal::ir::Node& n = scene->nodes[index];
            if (first) {
                min_x = max_x = n.editor_x;
                min_y = max_y = n.editor_y;
                first = false;
            } else {
                min_x = std::min(min_x, n.editor_x);
                min_y = std::min(min_y, n.editor_y);
                max_x = std::max(max_x, n.editor_x);
                max_y = std::max(max_y, n.editor_y);
            }
        }
        if (first) return; // 组员下标全越界（选区失效）

        // 建组节点（复用 create_group_node：成组与剧本导入共用同一套"造组"逻辑）。
        const std::string group_id =
            create_group_node(*scene, context, current_parent_id_,
                              ImVec2((min_x + max_x) * 0.5f, (min_y + max_y) * 0.5f));
        if (group_id.empty()) return; // 建组命令没生效（理论上不发生）

        context.commands.dispatch(
            std::make_unique<core::SetNodesParentCommand>(scene, members, group_id));

        // 恢复组员选区：AddNodeCommand 建组时把选区切到了组节点，这里切回组员，
        // 让用户仍看到"刚才哪些节点被收进了组"（组员此刻已归入子层，进组可见）。
        // members 是建组前捕获的下标，建组是尾部追加、不改已有下标，仍然有效。
        std::vector<core::EntityId> member_ids;
        for (std::size_t index : members) {
            if (index < scene->nodes.size()) {
                member_ids.push_back(core::node_entity(index));
            }
        }
        context.selection.set_many(std::move(member_ids));
    };

    {
        const std::vector<std::size_t> selected = selected_node_indices(*scene, context);
        // 至少选中 1 个节点才能成组（按钮始终可见，选区为空时点了无副作用）。
        if (toolbar_button("成组") && !selected.empty()) {
            group_selected(selected);
        }
    }

    // ---- 剧本导入（大量对话工作流，第 3 档）：粘贴 `角色：台词` 批量生成 Say 节点 ----
    if (toolbar_button("剧本导入")) {
        ImGui::OpenPopup(kScriptImportPopup);
    }

    char zoom_buf[32];
    std::snprintf(zoom_buf, sizeof(zoom_buf), "缩放 %d%%",
                  static_cast<int>(zoom_ * 100.0f + 0.5f));
    const float zoom_w = ImGui::CalcTextSize(zoom_buf).x;
    ensure_fit(zoom_w);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", zoom_buf);
    line_w += zoom_w;

    // ---- 搜索框：按 title / id 过滤当前层节点，回车在命中节点间循环聚焦 ----
    // 命中的节点照常显示，未命中的由画布叠半透明遮罩淡化；空查询 = 全部匹配。
    {
        const float search_w = 170.0f;
        ensure_fit(search_w);
        ImGui::SameLine();
        ImGui::PushID("node_graph_search");
        if (ImGui::InputTextWithHint("##search", "搜索节点 (回车跳转)", &search_query_)) {
            search_index_ = 0; // 查询变了，回车循环从头开始
        }
        const bool query_active = ImGui::IsItemActive();
        const bool enter_pressed = query_active && (ImGui::IsKeyPressed(ImGuiKey_Enter) ||
                                                    ImGui::IsKeyPressed(ImGuiKey_KeypadEnter));
        ImGui::PopID();
        if (!search_query_.empty()) {
            ImGui::SameLine();
            if (ImGui::SmallButton("×##clear_search")) {
                search_query_.clear();
                search_index_ = 0;
            }
        }
        // 回车：把第 search_index_ 个命中节点标记为待聚焦（画布已知尺寸后居中 + 选中），
        // 再按一次跳到下一个，循环往复——连续回车即可在命中节点之间巡览。
        if (enter_pressed && search_match_count_ > 0 && scene != nullptr) {
            search_index_ %= search_match_count_;
            std::size_t seen = 0;
            std::string matched;
            for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
                if (!node_matches_query(scene->nodes[i], search_query_)) continue;
                if (seen == search_index_) {
                    matched = scene->nodes[i].id;
                    break;
                }
                ++seen;
            }
            if (!matched.empty()) {
                search_focus_ = true;
                search_focus_node_ = matched;
            }
            search_index_ = (search_index_ + 1) % search_match_count_;
        }
        if (!search_query_.empty()) {
            ensure_fit(72.0f);
            ImGui::SameLine();
            ImGui::TextDisabled("%zu 命中", search_match_count_);
            line_w += 72.0f;
        }
    }

    // 处理外部聚焦请求（工程树双击 / 校验面板点击）：把节点居中并选中。
    if (focus_request_ > 0 && scene != nullptr && project_ != nullptr) {
        const std::size_t index = static_cast<std::size_t>(focus_request_ - 1);
        if (index < scene->nodes.size()) {
            const gal::ir::Node& node = scene->nodes[index];
            const ImVec2 view = ImGui::GetContentRegionAvail();
            if (view.x > 1.0f && view.y > 1.0f) {
                pan_x_ = view.x * 0.5f / zoom_ - (node.editor_x + kNodeWidth * 0.5f);
                pan_y_ = view.y * 0.5f / zoom_ - (node.editor_y + kNodeHeight * 0.5f);
            }
            // 按 node_id 选中，与工程树 / 校验面板同一口径；下标在增删后会漂，id 不会。
            core::select_node(*project_, context, scene->id, node.id);
        }
        focus_request_ = 0;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x <= 1.0f || avail.y <= 1.0f) {
        return;
    }
    canvas_w_ = avail.x;
    canvas_h_ = avail.y;

    // ---- 搜索过滤：算出当前查询下哪些节点命中（只在本层可见节点里找）----
    // matched_ids 同时喂给两处：画布给未命中的节点叠半透明遮罩淡化；回车跳转从中挑目标。
    // 查询变化时把回车循环游标归零，避免停在旧查询的游标位置上。
    std::unordered_set<std::string> matched_ids;
    search_match_count_ = 0;
    const bool search_active = scene != nullptr && !search_query_.empty();
    if (search_active) {
        const std::size_t hash = search_query_hash(search_query_);
        if (hash != search_query_hash_) {
            search_query_hash_ = hash;
            search_index_ = 0;
        }
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (node_matches_query(scene->nodes[i], search_query_)) {
                matched_ids.insert(scene->nodes[i].id);
                ++search_match_count_;
            }
        }
    }

    // ---- 处理搜索回车跳转：把命中的节点居中并选中（与工程树双击 / 校验定位同口径）----
    if (search_focus_ && scene != nullptr && !search_focus_node_.empty()) {
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (scene->nodes[i].id != search_focus_node_) continue;
            if (canvas_w_ > 1.0f && canvas_h_ > 1.0f) {
                pan_x_ = canvas_w_ * 0.5f / zoom_ - (scene->nodes[i].editor_x + kNodeWidth * 0.5f);
                pan_y_ = canvas_h_ * 0.5f / zoom_ - (scene->nodes[i].editor_y + kNodeHeight * 0.5f);
            }
            core::select_node(*project_, context, scene->id, scene->nodes[i].id);
            break;
        }
        search_focus_ = false;
        search_focus_node_.clear();
    }

    // ---- 进入子层后把本层节点居中：取本层节点的包围盒中心对齐到画布中心 ----
    if (center_level_request_ && scene != nullptr) {
        center_level_request_ = false;
        const ImVec2 view = avail;
        if (view.x > 1.0f && view.y > 1.0f && visible_count > 0) {
            float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
            bool first = true;
            for (const gal::ir::Node& node : scene->nodes) {
                // 用与 node_rect 相同的判定回溯有效父节点，只统计本层可见节点。
                std::string parent = node.parent_id;
                bool on_level = parent == current_parent_id_;
                int guard = 0;
                while (!on_level && !parent.empty() && guard++ < 64) {
                    const gal::ir::Node* p = scene->find_node(parent);
                    if (p == nullptr) {
                        parent.clear();
                        break;
                    }
                    parent = p->parent_id;
                    on_level = parent == current_parent_id_;
                }
                if (!on_level) continue;
                if (first) {
                    min_x = node.editor_x;
                    min_y = node.editor_y;
                    max_x = node.editor_x + kNodeWidth;
                    max_y = node.editor_y + kNodeHeight;
                    first = false;
                } else {
                    min_x = std::min(min_x, node.editor_x);
                    min_y = std::min(min_y, node.editor_y);
                    max_x = std::max(max_x, node.editor_x + kNodeWidth);
                    max_y = std::max(max_y, node.editor_y + kNodeHeight);
                }
            }
            if (!first) {
                const float cx = (min_x + max_x) * 0.5f;
                const float cy = (min_y + max_y) * 0.5f;
                // screen = origin + (editor + pan) * zoom，把包围盒中心移到画布中心。
                pan_x_ = view.x * 0.5f / zoom_ - cx;
                pan_y_ = view.y * 0.5f / zoom_ - cy;
            }
        }
    }

    // ---- 多选选中态：把选区 EntityId 解析回 node_id 集合 ----
    // 存储口径仍是 SelectionModel 的 EntityId（下标 + 1），但绘制 / 命中判定一律先换算成
    // node_id 再比对，和单选时的 core::selected_node_id() 完全一致：节点增删 / 撤销让下标
    // 漂移后，高亮仍然套在同一个节点上，不会串到别的节点。
    // 换算走共享的 collect_selected_ids（与成组的 selected_node_indices 同一实现，不重复）。
    std::unordered_set<std::string> selected_ids =
        scene != nullptr ? collect_selected_ids(*scene, context)
                         : std::unordered_set<std::string>{};

    // 选区 -> 当前 scene.nodes 下标（批量删除 / 批量拖动用）。
    // 按 node_id 反查而不是直接信任 EntityId：即使选区存的是旧下标，也只会命中
    // "现在仍然存在的那些节点"，不会误删 / 误拖到别的节点上。
    const auto collect_selected_indices = [&]() -> std::vector<std::size_t> {
        std::vector<std::size_t> out;
        if (scene == nullptr) return out;
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (selected_ids.count(scene->nodes[i].id) != 0) out.push_back(i);
        }
        return out;
    };

    // 批量删除：先统计"仍留在场景里的节点"指向待删节点的引用数。
    // 没有悬空引用就直接走复合命令（一条历史）；有则挂起等用户确认清不清引用。
    const auto commit_batch_delete = [&](bool clear_refs) {
        if (scene == nullptr || batch_delete_indices_.empty()) {
            batch_delete_pending_ = false;
            batch_delete_indices_.clear();
            return;
        }
        const bool ok = context.commands.dispatch(std::make_unique<core::RemoveNodesCommand>(
            scene, batch_delete_indices_, &context.selection, clear_refs));
        batch_delete_pending_ = false;
        batch_delete_indices_.clear();
        confirm_delete_ = false;
        context_node_ = -1;
        if (ok) ImGui::CloseCurrentPopup();
    };
    const auto begin_batch_delete = [&](const std::vector<std::size_t>& indices) {
        if (scene == nullptr || indices.empty()) return;
        int refs = 0;
        for (std::size_t index : indices) {
            refs += gal::ir::count_references(*scene, scene->nodes[index].id,
                                              static_cast<int>(index));
        }
        batch_delete_indices_ = indices;
        batch_delete_ref_count_ = refs;
        if (refs > 0) {
            batch_delete_pending_ = true;
        } else {
            commit_batch_delete(false);
        }
    };

    // InvisibleButton 占据整块可用区域并捕获输入；绘制区域由调用前的 cursor 记录。
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("##node_graph_canvas", avail);
    const bool hovered = ImGui::IsItemHovered();

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 canvas_min = origin;
    const ImVec2 canvas_max(origin.x + avail.x, origin.y + avail.y);
    dl->PushClipRect(canvas_min, canvas_max, true);

    const gal::ui::Theme& theme = context.theme;
    const ImU32 bg_color = to_imgui_color(theme.color(gal::ui::ThemeColor::BgSurface));
    dl->AddRectFilled(canvas_min, canvas_max, bg_color);

    // 浅色网格：跟随平移/缩放，按画布坐标每 50 单位一条线
    const ImU32 grid_raw = to_imgui_color(theme.color(gal::ui::ThemeColor::GridLine));
    const ImU32 grid_color = (grid_raw & 0x00FFFFFFu) | (48u << 24);
    const float gstep = 50.0f;
    const float gx0 = std::floor(-pan_x_ / gstep) * gstep;
    const float gy0 = std::floor(-pan_y_ / gstep) * gstep;
    for (float gx = gx0; gx + pan_x_ < avail.x / zoom_; gx += gstep) {
        const float sx = origin.x + (gx + pan_x_) * zoom_;
        if (sx > canvas_max.x) break;
        dl->AddLine(ImVec2(sx, canvas_min.y), ImVec2(sx, canvas_max.y), grid_color, 1.0f);
    }
    for (float gy = gy0; gy + pan_y_ < avail.y / zoom_; gy += gstep) {
        const float sy = origin.y + (gy + pan_y_) * zoom_;
        if (sy > canvas_max.y) break;
        dl->AddLine(ImVec2(canvas_min.x, sy), ImVec2(canvas_max.x, sy), grid_color, 1.0f);
    }

    const ImU32 hint_color = to_imgui_color(theme.color(gal::ui::ThemeColor::TextTertiary));
    const auto draw_hint = [&](const char* text, float y) {
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                    ImVec2(canvas_min.x + 10.0f, y), hint_color, text);
    };

    const bool has_nodes = visible_count > 0;
    if (!has_nodes) {
        draw_hint(scene == nullptr ? "未载入场景：节点图为空"
                                   : "该层级没有节点：在空白处右键新增，或双击节点进入子层",
                  canvas_min.y + 8.0f);
    }

    // 单个节点在屏幕上的矩形：临时拖拽偏移作用于本次拖拽组（多选时整组一起动）。
    const auto node_rect = [&](std::size_t i) -> std::pair<ImVec2, ImVec2> {
        const gal::ir::Node& node = scene->nodes[i];
        const bool dragged =
            std::find(drag_group_.begin(), drag_group_.end(), i) != drag_group_.end();
        const float dx = node.editor_x + (dragged ? drag_off_x_ : 0.0f);
        const float dy = node.editor_y + (dragged ? drag_off_y_ : 0.0f);
        const ImVec2 mn(origin.x + (dx + pan_x_) * zoom_,
                        origin.y + (dy + pan_y_) * zoom_);
        return {mn, ImVec2(mn.x + kNodeWidth * zoom_, mn.y + kNodeHeight * zoom_)};
    };

    // ---- 层级画布过滤：只显示"有效父节点 == current_parent_id_"的节点 ----
    // 有效父节点沿 parent_id 链向上回溯：父节点暂时不存在（孤立层）或已到顶层时按顶层处理，
    // 保证父节点被删 / 撤销后其子孙不会凭空消失，而是回落到顶层画布可见。
    const auto node_visible = [&](std::size_t i) -> bool {
        std::string parent = scene->nodes[i].parent_id;
        int guard = 0;
        while (!parent.empty() && guard++ < 64) {
            const gal::ir::Node* p = scene->find_node(parent);
            if (p == nullptr) {
                parent.clear();
                break;
            }
            if (parent == current_parent_id_) return true;
            parent = p->parent_id;
        }
        return parent == current_parent_id_;
    };

    // ---- 视口裁剪：节点矩形是否落在画布可视区内（带边距）----
    // 大量对话 = 一个场景几百个节点，若全量绘制，帧率随节点数线性下降且绝大多数
    // draw call 画在屏幕外被 clip 白扔。这里只裁"纯绘制"（节点本体 + 出边），
    // 不裁命中/框选——框选扫过视口外的节点仍要能选中，端口/拖拽命中也不受影响。
    // 边距留一个节点尺寸：缩放/平移到边缘时半露的节点不至于闪断。
    const auto node_on_screen = [&](const std::pair<ImVec2, ImVec2>& rect) -> bool {
        // 视口裁剪的纯几何判断在 rect_intersects_viewport（node_graph_panel.h，可单测）。
        const ViewportRect vp{canvas_min.x, canvas_min.y, canvas_max.x, canvas_max.y};
        return rect_intersects_viewport(rect.first.x, rect.first.y, rect.second.x, rect.second.y, vp);
    };

    const auto find_target = [&](const std::string& node_id) -> int {
        if (node_id.empty() || scene == nullptr) return -1;
        for (std::size_t j = 0; j < scene->nodes.size(); ++j) {
            if (scene->nodes[j].id == node_id) {
                // 跨层目标按"悬空"处理：本层只画一条短红线 + 问号，提示引用指向了别的层级。
                return node_visible(j) ? static_cast<int>(j) : -1;
            }
        }
        return -1;
    };

    // ---- 连线端口几何（端口只是交互热区，不改变节点本体绘制）----
    // 输出端口在节点右边（每条可跳转引用一个），输入端口在左边居中（收，不区分来源）。
    constexpr float kPortRadius = 7.0f;   // 交互热区半径（屏幕像素，不随缩放）
    constexpr float kPortHitRadius = 11.0f;

    // 每个节点的输出端口列表：纯 Say 等没有可跳转字段时为空，画布退回"默认出口"。
    std::vector<std::vector<gal::editor::ui_imgui::NodeOutPort>> out_slots_cache;
    if (has_nodes) {
        out_slots_cache.reserve(scene->nodes.size());
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            // 非本层的节点不参与画布交互，端口缓存一并留空。
            out_slots_cache.push_back(node_visible(i)
                                          ? gal::editor::ui_imgui::out_slots(scene->nodes[i])
                                          : std::vector<gal::editor::ui_imgui::NodeOutPort>{});
        }
    }
    const auto slot_count = [&](std::size_t i) {
        const std::size_t n = out_slots_cache[i].size();
        return n == 0 ? std::size_t{1} : n; // 无引用节点也画一个"默认出口"
    };
    // 第 slot 个输出端口（含默认出口）在屏幕上的位置。
    const auto out_port_pos = [&](std::size_t i, std::size_t slot) -> ImVec2 {
        const auto rect = node_rect(i);
        const std::size_t count = slot_count(i);
        const float body_h = (rect.second.y - kTitleHeight * zoom_) - rect.first.y;
        const float y = rect.first.y + kTitleHeight * zoom_ +
                        body_h * (static_cast<float>(slot) + 1.0f) /
                            (static_cast<float>(count) + 1.0f);
        return ImVec2(rect.second.x, y);
    };
    // 输入端口：节点左边居中。
    const auto in_port_pos = [&](std::size_t i) -> ImVec2 {
        const auto rect = node_rect(i);
        return ImVec2(rect.first.x, (rect.first.y + rect.second.y) * 0.5f);
    };
    // 鼠标悬停的端口：返回 (节点下标, 出口下标, 是否输入口)；没命中返回 false。
    const auto hit_port = [&](const ImVec2& mouse) -> std::tuple<int, std::size_t, bool> {
        if (!has_nodes) return {-1, std::size_t{0}, false};
        for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
            const std::size_t idx = static_cast<std::size_t>(i);
            if (!node_visible(idx)) continue; // 非本层节点不参与端口命中
            for (std::size_t s = 0; s < slot_count(idx); ++s) {
                const ImVec2 p = out_port_pos(idx, s);
                const float dx = mouse.x - p.x;
                const float dy = mouse.y - p.y;
                if (dx * dx + dy * dy <= kPortHitRadius * kPortHitRadius) return {i, s, false};
            }
            const ImVec2 in = in_port_pos(idx);
            const float dx = mouse.x - in.x;
            const float dy = mouse.y - in.y;
            if (dx * dx + dy * dy <= kPortHitRadius * kPortHitRadius) return {i, std::size_t{0}, true};
        }
        return {-1, std::size_t{0}, false};
    };

    ImGuiIO& io = ImGui::GetIO();
    const bool space_down = ImGui::IsKeyDown(ImGuiKey_Space);

    // ---- 输入处理 ----
    if (panning_) {
        pan_x_ += io.MouseDelta.x;
        pan_y_ += io.MouseDelta.y;
        if (right_panning_) {
            // 累计"按住期间"的位移：防止拖出去又拖回原点（净位移≈0）被误判成点击弹菜单。
            right_drag_sq_ += io.MouseDelta.x * io.MouseDelta.x + io.MouseDelta.y * io.MouseDelta.y;
        }
        const bool still_middle = ImGui::IsMouseDown(ImGuiMouseButton_Middle);
        const bool still_space_left = space_down && ImGui::IsMouseDown(ImGuiMouseButton_Left);
        const bool still_right = right_panning_ && ImGui::IsMouseDown(ImGuiMouseButton_Right);
        if (!still_middle && !still_space_left && !still_right) {
            panning_ = false;
            right_maybe_pan_ = false; // 平移结束后不再处于待定状态
        }
    } else if (right_maybe_pan_) {
        // 右键待定判定：只有右键仍按着才可能转平移。右键已松开（短按弹菜单那一下）
        // 必须立刻清掉待定状态，否则随后的鼠标移动会被误判成拖动 → 画布乱移。
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
            right_maybe_pan_ = false;
        } else {
            const float mdx = io.MousePos.x - right_press_x_;
            const float mdy = io.MousePos.y - right_press_y_;
            const bool moved = (mdx * mdx + mdy * mdy) > 36.0f; // > 6px 视为拖动
            if (moved) {
                right_maybe_pan_ = false;
                right_panning_ = true;
                panning_ = true;
            }
        }
    } else if (drag_node_ >= 0) {
        // 拖拽过程中只累加临时偏移，不碰 IR；释放时一次性提交移动命令（整组一条历史）。
        drag_off_x_ += io.MouseDelta.x / zoom_;
        drag_off_y_ += io.MouseDelta.y / zoom_;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            if (scene != nullptr && (drag_off_x_ != 0.0f || drag_off_y_ != 0.0f)) {
                // 只提交仍然有效的下标：拖拽期间不会增删节点，这里纯防御。
                std::vector<std::size_t> group;
                for (std::size_t index : drag_group_) {
                    if (index < scene->nodes.size()) group.push_back(index);
                }
                if (group.size() == 1) {
                    context.commands.dispatch(std::make_unique<core::MoveNodeCommand>(
                        scene, group.front(), drag_off_x_, drag_off_y_));
                } else if (group.size() > 1) {
                    context.commands.dispatch(std::make_unique<core::MoveNodesCommand>(
                        scene, std::move(group), drag_off_x_, drag_off_y_));
                }
            }
            drag_node_ = -1;
            drag_group_.clear();
            drag_off_x_ = 0.0f;
            drag_off_y_ = 0.0f;
        }
    } else if (link_dragging_) {
        // 连线拖拽：只更新跟随光标的临时端点；松手时落点决定目标节点。
        link_drag_mx_ = io.MousePos.x;
        link_drag_my_ = io.MousePos.y;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            const auto drop = hit_port(io.MousePos);
            int drop_node = std::get<0>(drop);
            if (drop_node < 0) {
                // 没落在端口上：退一步看是否落在某个节点本体上（更容易命中）。
                for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                    if (!node_visible(static_cast<std::size_t>(i))) continue;
                    const auto rect = node_rect(static_cast<std::size_t>(i));
                    if (io.MousePos.x >= rect.first.x && io.MousePos.x <= rect.second.x &&
                        io.MousePos.y >= rect.first.y && io.MousePos.y <= rect.second.y) {
                        drop_node = i;
                        break;
                    }
                }
            }
            if (drop_node >= 0 && scene != nullptr) {
                const bool from_input = link_drag_from_input_;
                const int src = from_input ? drop_node : link_drag_node_;
                const int dst = from_input ? link_drag_node_ : drop_node;
                const bool self_link = src == dst;
                if (!self_link) {
                    // from_input=false：拖拽从源节点输出口发起，out_slot 是源上的出口序号。
                    // from_input=true ：拖拽从目标节点输入口反向发起，落在源节点上时
                    // 命中的是源的某个输出口，out_slot 取落点的出口序号。
                    const std::size_t out_slot = from_input ? std::get<1>(drop)
                                                            : link_drag_slot_;
                    const std::vector<gal::editor::ui_imgui::NodeOutPort>& slots =
                        out_slots_cache[static_cast<std::size_t>(src)];
                    if (out_slot < slots.size() && slots.size() > 1) {
                        // 多个出口（多选项 / 条件真假）：先记住这次拖拽，稍后弹菜单让作者挑。
                        pending_link_.emplace(src, dst, out_slot, from_input, true);
                    } else if (out_slot < slots.size()) {
                        commit_node_link(context, *scene, src, dst, slots[out_slot]);
                    } else if (!from_input) {
                        // 源节点没有可跳转指令（纯 Say 等）：自动补一条默认 Jump 再连。
                        append_jump_and_link(context, *scene, static_cast<std::size_t>(src),
                                             static_cast<std::size_t>(dst));
                    }
                }
            }
            link_dragging_ = false;
            link_drag_node_ = -1;
            link_drag_from_input_ = false;
            link_drag_slot_ = 0;
        }
    } else if (retarget_active_) {
        // 改已有连线的目标端：固定端是源节点输出口，临时端跟随光标；松手落点决定新目标。
        retarget_mx_ = io.MousePos.x;
        retarget_my_ = io.MousePos.y;
        if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
            const auto finish = [&](int dst) {
                if (dst < 0 || scene == nullptr || retarget_src_ < 0 ||
                    retarget_src_ >= static_cast<int>(scene->nodes.size())) {
                    return;
                }
                // 源上可能有多条出口都指向原目标：一条时直接改；多条时先挂起，弹菜单挑改哪个。
                std::vector<std::size_t> matching;
                for (std::size_t s = 0; s < out_slots_cache[static_cast<std::size_t>(retarget_src_)].size(); ++s) {
                    const gal::editor::ui_imgui::NodeOutPort& slot =
                        out_slots_cache[static_cast<std::size_t>(retarget_src_)][s];
                    const gal::ir::Action& action =
                        scene->nodes[static_cast<std::size_t>(retarget_src_)].actions[slot.action_index];
                    std::string target;
                    if (slot.is_choice) {
                        if (slot.choice_index < action.choices.size()) {
                            target = action.choices[slot.choice_index].target_node;
                        }
                    } else {
                        const core::ActionField field =
                            slot.kind == gal::ir::NodeRefKind::BranchTrue
                                ? core::ActionField::TrueNode
                                : slot.kind == gal::ir::NodeRefKind::BranchFalse
                                      ? core::ActionField::FalseNode
                                      : core::ActionField::TargetNode;
                        target = core::action_field_get(action, field);
                    }
                    if (target == retarget_old_target_) matching.push_back(s);
                }
                if (matching.size() == 1) {
                    commit_retarget(context, *scene, retarget_src_,
                                    out_slots_cache[static_cast<std::size_t>(retarget_src_)][matching.front()],
                                    dst);
                } else if (matching.size() > 1) {
                    // 挂起待菜单确认：源上有多个出口都指向原目标，下一帧起在 PopClipRect 后
                    // 弹菜单让作者挑改哪个出口（菜单里按 retarget_old_target_ 重算出口列表）。
                    retarget_dst_ = dst;
                    retarget_menu_pending_ = true;
                    retarget_menu_opened_ = false;
                }
            };
            const auto drop = hit_port(io.MousePos);
            int drop_node = std::get<0>(drop);
            if (drop_node < 0) {
                // 没落在端口上：退一步看是否落在某个节点本体上（更容易命中）。
                for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                    if (!node_visible(static_cast<std::size_t>(i))) continue;
                    const auto rect = node_rect(static_cast<std::size_t>(i));
                    if (io.MousePos.x >= rect.first.x && io.MousePos.x <= rect.second.x &&
                        io.MousePos.y >= rect.first.y && io.MousePos.y <= rect.second.y) {
                        drop_node = i;
                        break;
                    }
                }
            }
            // 落回源节点自己 / 原目标 = 取消（幂等：目标没变不入历史，这里直接不发起）。
            if (drop_node >= 0 && drop_node != retarget_src_ &&
                scene->nodes[static_cast<std::size_t>(drop_node)].id != retarget_old_target_) {
                finish(drop_node);
            }
            retarget_active_ = false;
        }
    } else if (marquee_active_) {
        // 框选拖拽：只更新终点；松开时按相交规则落选区。
        // 中途按下右键 / 中键（去平移或弹菜单）就取消本次框选，避免残留半截选框。
        if (scene == nullptr || ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
            ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
            marquee_active_ = false;
        } else {
            marquee_end_x_ = io.MousePos.x;
            marquee_end_y_ = io.MousePos.y;
            if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
                const ImVec2 lo(std::min(marquee_start_x_, marquee_end_x_),
                                std::min(marquee_start_y_, marquee_end_y_));
                const ImVec2 hi(std::max(marquee_start_x_, marquee_end_x_),
                                std::max(marquee_start_y_, marquee_end_y_));
                marquee_active_ = false;
                const bool additive = io.KeyShift || io.KeyCtrl;
                // 位移小于阈值视为"点击空白"：无修饰键时清空选区（与 Esc 一致）。
                if (hi.x - lo.x <= 2.0f && hi.y - lo.y <= 2.0f) {
                    if (!additive) context.selection.clear();
                } else {
                    // 相交即选中：节点矩形只要碰到框（含部分压线）就算命中，
                    // 比"完全包含在框内"更友好，大框扫过边缘节点也不会漏。
                    std::vector<core::EntityId> hits;
                    for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
                        if (!node_visible(i)) continue; // 框选只落在当前层可见节点上
                        const auto rect = node_rect(i);
                        const bool intersect = rect.first.x <= hi.x && rect.second.x >= lo.x &&
                                                rect.first.y <= hi.y && rect.second.y >= lo.y;
                        if (intersect) hits.push_back(core::node_entity(i));
                    }
                    if (additive) {
                        // Shift / Ctrl + 框选：在现有选区上并集去重（加选）。
                        std::vector<core::EntityId> merged = context.selection.ids();
                        for (core::EntityId id : hits) {
                            if (std::find(merged.begin(), merged.end(), id) == merged.end()) {
                                merged.push_back(id);
                            }
                        }
                        context.selection.set_many(std::move(merged));
                    } else {
                        context.selection.set_many(std::move(hits));
                    }
                }
            }
        }
    } else if (hovered) {
        // 滚轮缩放：以鼠标所在画布点为锚点，缩放前后该点保持不动。
        if (io.MouseWheel != 0.0f) {
            const float old_zoom = zoom_;
            zoom_ = std::clamp(zoom_ * (io.MouseWheel > 0.0f ? 1.1f : 1.0f / 1.1f),
                               kZoomMin, kZoomMax);
            const ImVec2 mouse_in_canvas(io.MousePos.x - origin.x, io.MousePos.y - origin.y);
            pan_x_ += mouse_in_canvas.x / zoom_ - mouse_in_canvas.x / old_zoom;
            pan_y_ += mouse_in_canvas.y / zoom_ - mouse_in_canvas.y / old_zoom;
        }

        // 平移手势：中键、或 Space+左键。右键平移不在这里启动，而是先记"待定点"
        // （right_maybe_pan_），移动超阈值才转平移——这样右键短按仍能弹上下文菜单。
        const bool pan_click = ImGui::IsMouseClicked(ImGuiMouseButton_Middle) ||
                               (space_down && ImGui::IsMouseClicked(ImGuiMouseButton_Left));
        if (pan_click) {
            panning_ = true;
            right_panning_ = false; // 中键/空格平移不是右键平移
        } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            // 右键按下：先记待定点，交给上方 right_maybe_pan_ 分支判定拖动 or 菜单。
            right_maybe_pan_ = true;
            right_press_x_ = io.MousePos.x;
            right_press_y_ = io.MousePos.y;
            right_drag_sq_ = 0.0f;
        } else if (has_nodes && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            // ---- 优先级 0：Alt + 点已有连线的目标端（画在目标节点输入口上的箭头）改目标 ----
            // 用 Alt 消歧：目标箭头与"目标节点输入口"重合，普通点击仍是新建连线（反向拖），
            // Alt + 点击才是抓起这条已有连线的目标端换目标。固定端落在源节点输出口，
            // 松手落点决定新目标，写回复用 dispatch_node_link_target（幂等：目标相同不入历史）。
            if (io.KeyAlt) {
                const auto port = hit_port(io.MousePos);
                const int dst = std::get<0>(port);
                if (std::get<2>(port) && dst >= 0) {
                    const std::string& target_id =
                        scene->nodes[static_cast<std::size_t>(dst)].id;
                    // 收集所有指向该目标的连线尾端（源出口在目标输入口上重合），交给纯函数判命中。
                    std::vector<gal::editor::ui_imgui::LinkEndpoint> endpoints;
                    for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
                        if (!node_visible(i)) continue;
                        const gal::ir::Node& node = scene->nodes[i];
                        const std::vector<gal::editor::ui_imgui::NodeOutPort>& slots =
                            out_slots_cache[i];
                        for (std::size_t s = 0; s < slots.size(); ++s) {
                            const gal::ir::Action& action = node.actions[slots[s].action_index];
                            std::string target;
                            if (slots[s].is_choice) {
                                if (slots[s].choice_index < action.choices.size()) {
                                    target = action.choices[slots[s].choice_index].target_node;
                                }
                            } else {
                                const core::ActionField field =
                                    slots[s].kind == gal::ir::NodeRefKind::BranchTrue
                                        ? core::ActionField::TrueNode
                                        : slots[s].kind == gal::ir::NodeRefKind::BranchFalse
                                              ? core::ActionField::FalseNode
                                              : core::ActionField::TargetNode;
                                target = core::action_field_get(action, field);
                            }
                            if (target != target_id) continue;
                            const ImVec2 p = in_port_pos(static_cast<std::size_t>(dst));
                            endpoints.push_back({static_cast<int>(i), s, p.x, p.y});
                        }
                    }
                    const auto hit = gal::editor::ui_imgui::find_link_endpoint_hit(
                        *scene, endpoints, target_id, io.MousePos.x, io.MousePos.y,
                        kPortHitRadius);
                    // 自己连自己的连线尾端没有改目标的意义，排除。
                    if (hit.source >= 0 && hit.source != dst) {
                        retarget_active_ = true;
                        retarget_src_ = hit.source;
                        retarget_old_target_ = target_id;
                        retarget_grab_slot_ = hit.out_slot;
                    }
                }
            }
            // 端口优先于节点本体：点在端口上就开始连线拖拽，而不是移动 / 选中节点。
            if (!retarget_active_) {
            const auto port = hit_port(io.MousePos);
            if (std::get<0>(port) >= 0) {
                link_dragging_ = true;
                link_drag_node_ = std::get<0>(port);
                link_drag_slot_ = std::get<1>(port);
                link_drag_from_input_ = std::get<2>(port);
                link_drag_mx_ = io.MousePos.x;
                link_drag_my_ = io.MousePos.y;
            } else {
            // 从后往前命中测试，后绘制的节点在上层。
            int hit = -1;
            for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                if (!node_visible(static_cast<std::size_t>(i))) continue;
                const auto rect = node_rect(static_cast<std::size_t>(i));
                const ImVec2& mn = rect.first;
                const ImVec2& mx = rect.second;
                if (io.MousePos.x < mn.x || io.MousePos.x > mx.x ||
                    io.MousePos.y < mn.y || io.MousePos.y > mx.y) {
                    continue;
                }
                hit = i;
                break;
            }
            if (hit >= 0) {
                const std::size_t index = static_cast<std::size_t>(hit);
                const gal::ir::Node& node = scene->nodes[index];
                // 双击节点本体：进入它的 Action 视图——把该节点的指令序列（Action）显示成
                // 一列卡片，按执行顺序排列，点卡片看详情。这是"钻进节点看内部"的主入口，
                // 任意节点都能进（节点至少有指令可看）。parent_id 子层导航改由右键菜单
                // 「进入此节点的子层」承担，两者不再抢双击。
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    enter_action_view(node.id);
                    return;
                }
                const bool was_selected = selected_ids.count(node.id) != 0;
                // Shift / Ctrl + 点击：切换该节点的选中（多选 / 减选）。
                // 普通点击：未选中才单选（与工程树 / 校验面板 / Inspector 同一口径）；
                // 已经处于多选里的节点不再"塌缩"成单选，否则一拖就把整组选区弄没了。
                if (io.KeyShift || io.KeyCtrl) {
                    context.selection.toggle(core::node_entity(index));
                } else if (!was_selected) {
                    core::select_node(*project_, context, scene->id, node.id);
                }
                const auto rect = node_rect(index);
                if (io.MousePos.y <= rect.first.y + kTitleHeight * zoom_) {
                    drag_node_ = hit;
                    drag_off_x_ = 0.0f;
                    drag_off_y_ = 0.0f;
                    // 现在仍被选中的节点 + 多选：整组一起拖；否则只拖它自己。
                    drag_group_.clear();
                    if (selected_ids.count(node.id) != 0 && selected_ids.size() > 1) {
                        drag_group_ = collect_selected_indices();
                    }
                    if (std::find(drag_group_.begin(), drag_group_.end(), index) ==
                        drag_group_.end()) {
                        drag_group_.push_back(index);
                    }
                }
            } else {
                // 点到空白：开始框选。拖动超阈值画选框；原地松开视为点击（清空选区）。
                marquee_active_ = true;
                marquee_start_x_ = io.MousePos.x;
                marquee_start_y_ = io.MousePos.y;
                marquee_end_x_ = io.MousePos.x;
                marquee_end_y_ = io.MousePos.y;
            }
            }
            } // end if (!retarget_active_)
        }
    }

    // ---- 键盘：Esc 清空选区；Delete 删除选中（多选批量走复合命令，可撤销）----
    if (scene != nullptr && ImGui::IsWindowFocused()) {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            context.selection.clear();
        }
        // 确认菜单开着时不重复触发（否则在确认界面再按 Delete 会重置待删快照）。
        // Delete 键由 editor_app 的 SDL 事件循环统一处理（先于本面板绘制执行）：
        // 单选删一个、多选走 RemoveNodesCommand 一条历史删整批。这里不再重复监听，
        // 否则 app 已清空/缩减选区后本帧 IsKeyPressed(Delete) 仍为真，会拿到过期选区
        // 二次解释成删除。批量删除的 UI 入口在右键菜单「删除选中节点（N）」。
    }

    // ---- 右键上下文：仅在"按下后几乎未移动、松开时仍在画布内"才弹菜单 ----
    if (scene != nullptr) {
        if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
            right_pressed_ = true;
            right_press_x_ = io.MousePos.x;
            right_press_y_ = io.MousePos.y;
        }
        if (right_pressed_ && ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            right_pressed_ = false;
            right_maybe_pan_ = false; // 松开即退出待定，避免之后移动鼠标误触发平移
            const float mx = io.MousePos.x;
            const float my = io.MousePos.y;
            const float ddx = mx - right_press_x_;
            const float ddy = my - right_press_y_;
            const bool inside = mx >= canvas_min.x && mx <= canvas_max.x &&
                                my >= canvas_min.y && my <= canvas_max.y;
            // 两个条件都要满足才当点击：原地松开（净位移<=6px）且期间没发生长按拖动
            // （累计位移<=阈值）。后者防止"拖出去又拖回原点才松手"被误判成点击弹菜单。
            const bool click_like = ddx * ddx + ddy * ddy <= 36.0f && right_drag_sq_ <= 36.0f;
            if (inside && click_like) {
                int hit = -1;
                for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                    if (!node_visible(static_cast<std::size_t>(i))) continue;
                    const auto rect = node_rect(static_cast<std::size_t>(i));
                    if (mx >= rect.first.x && mx <= rect.second.x &&
                        my >= rect.first.y && my <= rect.second.y) {
                        hit = i;
                        break;
                    }
                }
                context_node_ = hit;
                // 屏幕坐标反算回编辑器坐标：screen = origin + (editor + pan) * zoom
                context_editor_x_ = (mx - origin.x) / zoom_ - pan_x_;
                context_editor_y_ = (my - origin.y) / zoom_ - pan_y_;
                confirm_delete_ = false;
                ImGui::OpenPopup(kContextPopup);
            }
        }
    }

    // ---- 连线（先画，节点覆盖其上）----
    if (has_nodes) {
        // 从源节点的第 slot 个输出端口画到目标节点的输入端口；端口位置见 out_port_pos / in_port_pos。
        const auto draw_link = [&](std::size_t src_i, std::size_t src_slot,
                                   const std::string& target_id, ImU32 color) {
            if (target_id.empty()) return;
            const ImVec2 p1 = out_port_pos(src_i, src_slot);
            const int dst = find_target(target_id);
            if (dst < 0) {
                // 悬空目标：短红线 + 问号，提示 IR 中的引用需要修正。
                const ImVec2 p2(p1.x + 30.0f * zoom_, p1.y);
                dl->AddLine(p1, p2, color, 2.0f * zoom_);
                dl->AddCircleFilled(p2, 3.0f * zoom_, color);
                dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * zoom_,
                            ImVec2(p2.x + 5.0f * zoom_, p2.y - 9.0f * zoom_), color, "?");
                return;
            }
            const ImVec2 p2 = in_port_pos(static_cast<std::size_t>(dst));
            const float dx = std::clamp(std::fabs(p2.x - p1.x) * 0.5f,
                                        30.0f * zoom_, 120.0f * zoom_);
            dl->AddBezierCubic(p1, ImVec2(p1.x + dx, p1.y),
                               ImVec2(p2.x - dx, p2.y), p2, color, 2.0f * zoom_);
            const float a = 7.0f * zoom_;
            dl->AddTriangleFilled(p2, ImVec2(p2.x - a, p2.y - a * 0.6f),
                                  ImVec2(p2.x - a, p2.y + a * 0.6f), color);
        };

        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (!node_visible(i)) continue; // 只画当前层的出边
            // 视口裁剪：源节点在屏幕外就跳过它发出的所有连线。源不可见时线从屏外
            // 出发本来看不见，不会出现"半截线"；悬空目标（问号）也只在源可见时提示。
            // 目标在屏外、源在屏内时照画（曲线被 clip 截断，属正常边缘观感）。
            if (!node_on_screen(node_rect(i))) continue;
            const gal::ir::Node& node = scene->nodes[i];
            const std::vector<gal::editor::ui_imgui::NodeOutPort>& slots = out_slots_cache[i];
            for (std::size_t s = 0; s < slots.size(); ++s) {
                // 连线语义仍由 ir::for_each_node_ref 的字段划分决定；这里按字段直读当前值，
                // 因为 Condition 的 true_node 为空时按 kind 认领会把 false_node 误当真分支。
                const gal::ir::Action& action = node.actions[slots[s].action_index];
                std::string target;
                if (slots[s].is_choice) {
                    if (slots[s].choice_index < action.choices.size()) {
                        target = action.choices[slots[s].choice_index].target_node;
                    }
                } else {
                    const core::ActionField field =
                        slots[s].kind == gal::ir::NodeRefKind::BranchTrue
                            ? core::ActionField::TrueNode
                            : slots[s].kind == gal::ir::NodeRefKind::BranchFalse
                                  ? core::ActionField::FalseNode
                                  : core::ActionField::TargetNode;
                    target = core::action_field_get(action, field);
                }
                draw_link(i, s, target, link_color(theme, slots[s].kind));
            }
        }

        // ---- 拖拽中的临时连线（跟随光标，落在有效目标上时高亮该目标）----
        if (link_dragging_ && link_drag_node_ >= 0 &&
            link_drag_node_ < static_cast<int>(scene->nodes.size())) {
            const std::size_t src_idx = static_cast<std::size_t>(link_drag_node_);
            const ImVec2 fixed = link_drag_from_input_
                                     ? in_port_pos(src_idx)
                                     : out_port_pos(src_idx, link_drag_slot_);
            const ImVec2 cursor(link_drag_mx_, link_drag_my_);
            const ImU32 drag_color = to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary));
            const float dx = std::clamp(std::fabs(cursor.x - fixed.x) * 0.5f,
                                        30.0f * zoom_, 120.0f * zoom_);
            const ImVec2 c1 = link_drag_from_input_ ? ImVec2(fixed.x - dx, fixed.y)
                                                    : ImVec2(fixed.x + dx, fixed.y);
            const ImVec2 c2 = link_drag_from_input_ ? ImVec2(cursor.x + dx, cursor.y)
                                                    : ImVec2(cursor.x - dx, cursor.y);
            dl->AddBezierCubic(fixed, c1, c2, cursor, drag_color, 2.0f * zoom_);
            dl->AddCircleFilled(cursor, 3.0f * zoom_, drag_color);

            // 光标落在某个节点上（且不是自己）→ 高亮它作为可投放目标。
            int hover_target = -1;
            const auto port = hit_port(cursor);
            if (std::get<0>(port) >= 0) {
                hover_target = std::get<0>(port);
            } else {
                for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                    if (!node_visible(static_cast<std::size_t>(i))) continue;
                    const auto rect = node_rect(static_cast<std::size_t>(i));
                    if (cursor.x >= rect.first.x && cursor.x <= rect.second.x &&
                        cursor.y >= rect.first.y && cursor.y <= rect.second.y) {
                        hover_target = i;
                        break;
                    }
                }
            }
            if (hover_target >= 0 && hover_target != link_drag_node_) {
                const auto rect = node_rect(static_cast<std::size_t>(hover_target));
                dl->AddRect(rect.first, rect.second, drag_color, 8.0f * zoom_, 0, 3.0f * zoom_);
            }
        }

        // ---- 改目标端拖拽中的临时连线：固定端 = 源节点输出口，落在有效目标上时高亮它 ----
        if (retarget_active_ && retarget_src_ >= 0 &&
            retarget_src_ < static_cast<int>(scene->nodes.size())) {
            const std::size_t src_idx = static_cast<std::size_t>(retarget_src_);
            const ImVec2 fixed = out_port_pos(src_idx, retarget_grab_slot_);
            const ImVec2 cursor(retarget_mx_, retarget_my_);
            const ImU32 drag_color = to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary));
            const float dx = std::clamp(std::fabs(cursor.x - fixed.x) * 0.5f,
                                        30.0f * zoom_, 120.0f * zoom_);
            const ImVec2 c1(fixed.x + dx, fixed.y);
            const ImVec2 c2(cursor.x - dx, cursor.y);
            dl->AddBezierCubic(fixed, c1, c2, cursor, drag_color, 2.0f * zoom_);
            dl->AddCircleFilled(cursor, 3.0f * zoom_, drag_color);

            // 光标落在某个节点上（不是源 / 原目标）→ 高亮它作为新目标。
            int hover_target = -1;
            const auto port = hit_port(cursor);
            if (std::get<0>(port) >= 0) {
                hover_target = std::get<0>(port);
            } else {
                for (int i = static_cast<int>(scene->nodes.size()) - 1; i >= 0; --i) {
                    if (!node_visible(static_cast<std::size_t>(i))) continue;
                    const auto rect = node_rect(static_cast<std::size_t>(i));
                    if (cursor.x >= rect.first.x && cursor.x <= rect.second.x &&
                        cursor.y >= rect.first.y && cursor.y <= rect.second.y) {
                        hover_target = i;
                        break;
                    }
                }
            }
            const std::string hover_id =
                hover_target >= 0 ? scene->nodes[static_cast<std::size_t>(hover_target)].id : "";
            if (hover_target >= 0 && hover_target != retarget_src_ && hover_id != retarget_old_target_) {
                const auto rect = node_rect(static_cast<std::size_t>(hover_target));
                dl->AddRect(rect.first, rect.second, drag_color, 8.0f * zoom_, 0, 3.0f * zoom_);
            }
        }

        // ---- 节点 ----
        const ImU32 text_color = to_imgui_color(theme.color(gal::ui::ThemeColor::TextPrimary));
        const ImU32 text_secondary = to_imgui_color(theme.color(gal::ui::ThemeColor::TextSecondary));
        // 先统计每个父节点 id 的子节点数：用于在标题栏画「子层」角标，让作者一眼看出
        // 哪些节点能双击进入子层（没有角标的节点双击无反应，避免误以为功能坏了）。
        // 与双击 / 右键「进入此节点的子层」的 has_child 判定完全同口径（按 parent_id 计数）。
        std::map<std::string, int> child_counts;
        for (const gal::ir::Node& n : scene->nodes) {
            if (!n.parent_id.empty()) ++child_counts[n.parent_id];
        }
        // 选中态按 node_id 集合比对：多选时同一套口径——把选区 EntityId 解析回 node_id
        // 再和 node.id 比，而不是直接比"下标派生的 EntityId"。节点增删 / 撤销 / 重排后
        // 下标会变，按 id 比对选中框才会一直套在同一批节点上（和 Inspector / 剧情编辑一致）。
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (!node_visible(i)) continue; // 只绘制当前层的节点
            const auto rect = node_rect(i);
            if (!node_on_screen(rect)) continue; // 视口裁剪：屏幕外节点不绘制（框选/命中不受影响）
            const gal::ir::Node& node = scene->nodes[i];
            const bool selected = selected_ids.count(node.id) != 0;

            const float rounding = 8.0f * zoom_;
            const float title_h = kTitleHeight * zoom_;
            dl->AddRectFilled(rect.first, rect.second,
                              to_imgui_color(theme.color(gal::ui::ThemeColor::NodeBg)), rounding);
            const ImU32 title_fill = selected
                ? to_imgui_color(theme.color(gal::ui::ThemeColor::AccentSubtle))
                : to_imgui_color(theme.color(gal::ui::ThemeColor::BgRaised));
            dl->AddRectFilled(rect.first, ImVec2(rect.second.x, rect.first.y + title_h),
                              title_fill, rounding, ImDrawFlags_RoundTop);

            const ImU32 border = selected
                ? to_imgui_color(theme.color(gal::ui::ThemeColor::NodeSelected))
                : to_imgui_color(theme.color(gal::ui::ThemeColor::NodeBorder));
            dl->AddRect(rect.first, rect.second, border, rounding, selected ? 2.5f : 1.5f);
            dl->AddLine(ImVec2(rect.first.x, rect.first.y + title_h),
                        ImVec2(rect.second.x, rect.first.y + title_h), border, 1.0f);

            const float font_size = ImGui::GetFontSize() * zoom_;
            dl->PushClipRect(ImVec2(rect.first.x + 4.0f, rect.first.y),
                             ImVec2(rect.second.x - 4.0f, rect.first.y + title_h), true);
            dl->AddText(ImGui::GetFont(), font_size,
                        ImVec2(rect.first.x + 8.0f * zoom_,
                               rect.first.y + (title_h - font_size) * 0.5f),
                        selected ? to_imgui_color(theme.color(gal::ui::ThemeColor::TextOnAccent))
                                 : text_color,
                        node.title.c_str());
            // 标题栏右侧「子层」角标：本节点有子节点时显示「⧉N」（N=子节点数），提示可双击
            // 进入子层。没有角标 = 没有子节点，双击无反应——把「能不能双击进去」变成一眼可见，
            // 消除「双击父节点没进去」的困惑（Action 数 ≠ 子节点数，此前完全看不出能否进入）。
            const auto cc_it = child_counts.find(node.id);
            if (cc_it != child_counts.end() && cc_it->second > 0) {
                const std::string badge = std::to_string(cc_it->second) + " 子层";
                const float badge_fs = font_size * 0.78f;
                const ImVec2 badge_sz = ImGui::CalcTextSize(badge.c_str());
                const float badge_w = badge_sz.x + 12.0f * zoom_;
                const float badge_h = title_h - 6.0f * zoom_;
                const ImVec2 bmin(rect.second.x - badge_w - 7.0f * zoom_,
                                  rect.first.y + 3.0f * zoom_);
                const ImVec2 bmax(rect.second.x - 7.0f * zoom_, bmin.y + badge_h);
                dl->AddRectFilled(bmin, bmax,
                                  to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary)),
                                  badge_h * 0.5f);
                dl->AddText(ImGui::GetFont(), badge_fs,
                            ImVec2(bmin.x + 6.0f * zoom_,
                                   bmin.y + (badge_h - badge_sz.y) * 0.5f),
                            to_imgui_color(theme.color(gal::ui::ThemeColor::TextOnAccent)),
                            badge.c_str());
            }
            dl->PopClipRect();

            const std::string count_text = std::to_string(node.actions.size()) + " 个 Action";
            dl->AddText(ImGui::GetFont(), font_size * 0.82f,
                        ImVec2(rect.first.x + 10.0f * zoom_, rect.first.y + title_h + 10.0f * zoom_),
                        text_secondary, count_text.c_str());

            // ---- 搜索淡化：查询激活时给未命中节点叠一层背景色遮罩，命中的保持醒目 ----
            // 叠在节点之上、端口之下：端口热区仍可点，节点内容退到背景里。遮罩用主题画布底色
            // 半透明，跟随明暗主题（比写死灰色在深色主题下不发闷）。
            if (search_active && matched_ids.count(node.id) == 0) {
                const ImU32 dim = (to_imgui_color(theme.color(gal::ui::ThemeColor::BgSurface)) &
                                   0x00FFFFFFu) |
                                  (150u << 24); // alpha 150：能看见轮廓但不抢焦点
                dl->AddRectFilled(rect.first, rect.second, dim, rounding);
            }

            // ---- 端口（画在节点之上的交互热区，不改节点本体绘制）----
            // 输出口：默认色圆点；输入口：小一号的环。悬停 / 拖拽中高亮成强调色。
            const ImU32 port_border = to_imgui_color(theme.color(gal::ui::ThemeColor::NodeBorder));
            const ImU32 port_out = to_imgui_color(theme.color(gal::ui::ThemeColor::TextTertiary));
            const ImU32 port_in = to_imgui_color(theme.color(gal::ui::ThemeColor::TextSecondary));
            const ImU32 port_hot = to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary));
            const auto port_hot_now = [&](std::size_t slot, bool is_input) -> bool {
                if (link_dragging_) {
                    // 拖拽中：非源节点的端口都亮起来，提示"可以放到这里"。
                    return static_cast<int>(i) != link_drag_node_;
                }
                if (!hovered) return false;
                const auto hp = hit_port(io.MousePos);
                return std::get<0>(hp) == static_cast<int>(i) &&
                       std::get<2>(hp) == is_input &&
                       (is_input || std::get<1>(hp) == slot);
            };
            const std::size_t out_count = slot_count(i);
            for (std::size_t s = 0; s < out_count; ++s) {
                const ImVec2 p = out_port_pos(i, s);
                const ImU32 fill = port_hot_now(s, false) ? port_hot : port_out;
                dl->AddCircleFilled(p, kPortRadius, fill);
                dl->AddCircle(p, kPortRadius, port_border, 0, 1.5f);
            }
            const ImVec2 in_p = in_port_pos(i);
            const ImU32 in_fill = port_hot_now(0, true) ? port_hot : port_in;
            dl->AddCircleFilled(in_p, kPortRadius * 0.8f, in_fill);
            dl->AddCircle(in_p, kPortRadius * 0.8f, port_border, 0, 1.5f);
        }

        // ---- 框选矩形：画在节点之上，仍受画布裁剪 ----
        if (marquee_active_) {
            const ImVec2 lo(std::min(marquee_start_x_, marquee_end_x_),
                            std::min(marquee_start_y_, marquee_end_y_));
            const ImVec2 hi(std::max(marquee_start_x_, marquee_end_x_),
                            std::max(marquee_start_y_, marquee_end_y_));
            const ImU32 accent =
                to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary));
            // 半透填充用固定淡蓝（主题强调色的 alpha 变体更直观），边框用主题强调色。
            dl->AddRectFilled(lo, hi, IM_COL32(90, 150, 255, 40));
            dl->AddRect(lo, hi, accent, 0.0f, 0, 1.5f);
        }

        // 底部提示在窄画布下会被裁（面板UI审查 第12条）：按可用宽度决定单行或两行。
        const float hint_avail = avail.x - 20.0f;
        const char* hint_line1 = "滚轮缩放 · 右键长按平移 · 拖标题移动 · 空白框选多选";
        const char* hint_line2 = "拖端口连线 · Shift/Ctrl 加选 · 右键节点运行 / 复制 / 删除";
        const float hint1_w = ImGui::CalcTextSize(hint_line1).x;
        const float line_h = ImGui::GetTextLineHeight();
        if (hint1_w <= hint_avail) {
            draw_hint("滚轮缩放 · 右键长按拖动平移 · 拖拽标题移动节点 · 拖端口连线 · 右键菜单",
                      canvas_max.y - line_h - 8.0f);
        } else {
            const float base_y = canvas_max.y - line_h * 2.0f - 10.0f;
            draw_hint(hint_line1, base_y);
            draw_hint(hint_line2, base_y + line_h + 2.0f);
        }
    }

    dl->PopClipRect();

    // ---- 连线落点有多个出口时弹菜单（在 PopClipRect 之后，避免被画布裁剪）----
    // 场景：多选项节点 / 条件真假分支有多个输出口，拖到目标后让作者挑"连到哪个口"。
    // 反向拖拽（从输入口拖到源节点）时，菜单列出源节点的出口，语义完全一致。
    if (scene != nullptr && pending_link_.has_value()) {
        const int node_count = static_cast<int>(scene->nodes.size());
        const PendingLink& link = *pending_link_;
        const bool stale = link.source >= node_count || link.target >= node_count;
        const std::vector<NodeOutPort> slots =
            stale ? std::vector<NodeOutPort>{}
                  : out_slots(scene->nodes[static_cast<std::size_t>(link.source)]);
        if (stale || link.to_slot >= slots.size()) {
            // 菜单跨帧存活，节点可能已被删除 / 撤销，或出口数变了：安静放弃这次连线。
            pending_link_.reset();
        } else if (!link_menu_opened_) {
            ImGui::SetNextWindowPos(ImVec2(link_drag_mx_, link_drag_my_));
            ImGui::OpenPopup(kLinkTargetPopup);
            link_menu_opened_ = true;
        } else if (ImGui::BeginPopup(kLinkTargetPopup)) {
            const std::size_t src_idx = static_cast<std::size_t>(link.source);
            const std::size_t dst_idx = static_cast<std::size_t>(link.target);
            const char* dst_title = scene->nodes[dst_idx].title.c_str();
            ImGui::TextDisabled(link.is_from_input ? "从「%s」连出 ->" : "连到「%s」 <-",
                                dst_title);
            ImGui::Separator();
            for (std::size_t s = 0; s < slots.size(); ++s) {
                const std::string label = out_slot_label(scene->nodes[src_idx], slots[s]);
                if (ImGui::MenuItem(label.c_str())) {
                    commit_node_link(context, *scene, link.source, link.target, slots[s]);
                    ImGui::CloseCurrentPopup();
                    pending_link_.reset();
                }
            }
            ImGui::EndPopup();
        } else {
            pending_link_.reset(); // 用户点在菜单外：取消
        }
        if (!pending_link_.has_value()) link_menu_opened_ = false;
    }

    // ---- 改目标端挂起时的出口挑选菜单（在 PopClipRect 之后，避免被画布裁剪）----
    // 源节点有多个出口都指向原目标时，松手后让作者挑"改哪条出口连向新目标"。
    // 列表按 retarget_old_target_ 重算（只有仍指向原目标的出口才列出来）。
    if (scene != nullptr && retarget_menu_pending_) {
        const int node_count = static_cast<int>(scene->nodes.size());
        const bool stale = retarget_src_ < 0 || retarget_src_ >= node_count ||
                           retarget_dst_ < 0 || retarget_dst_ >= node_count;
        if (stale) {
            retarget_menu_pending_ = false; // 菜单跨帧存活，节点可能已被删 / 撤销：安静放弃
        } else if (!retarget_menu_opened_) {
            ImGui::SetNextWindowPos(ImVec2(retarget_mx_, retarget_my_));
            ImGui::OpenPopup(kRetargetPopup);
            retarget_menu_opened_ = true;
        } else if (ImGui::BeginPopup(kRetargetPopup)) {
            const std::size_t src_idx = static_cast<std::size_t>(retarget_src_);
            const std::string new_title = scene->nodes[static_cast<std::size_t>(retarget_dst_)].title;
            ImGui::TextDisabled("把指向「%s」的连线改到「%s」", retarget_old_target_.c_str(),
                                new_title.c_str());
            ImGui::Separator();
            const std::vector<NodeOutPort>& slots = out_slots(scene->nodes[src_idx]);
            for (std::size_t s = 0; s < slots.size(); ++s) {
                // 只列当前仍指向原目标的出口，其余出口与新目标无关，不改。
                const gal::ir::Action& action = scene->nodes[src_idx].actions[slots[s].action_index];
                std::string cur;
                if (slots[s].is_choice) {
                    if (slots[s].choice_index < action.choices.size()) {
                        cur = action.choices[slots[s].choice_index].target_node;
                    }
                } else {
                    const core::ActionField field =
                        slots[s].kind == gal::ir::NodeRefKind::BranchTrue
                            ? core::ActionField::TrueNode
                            : slots[s].kind == gal::ir::NodeRefKind::BranchFalse
                                  ? core::ActionField::FalseNode
                                  : core::ActionField::TargetNode;
                    cur = core::action_field_get(action, field);
                }
                if (cur != retarget_old_target_) continue;
                const std::string label = out_slot_label(scene->nodes[src_idx], slots[s]);
                if (ImGui::MenuItem(label.c_str())) {
                    commit_retarget(context, *scene, retarget_src_, slots[s], retarget_dst_);
                    ImGui::CloseCurrentPopup();
                    retarget_menu_pending_ = false;
                }
            }
            ImGui::EndPopup();
        } else {
            retarget_menu_pending_ = false; // 用户点在菜单外：取消
        }
        if (!retarget_menu_pending_) retarget_menu_opened_ = false;
    }

    // ---- 右键弹出菜单（在 PopClipRect 之后，避免被画布裁剪）----
    // 确认菜单被关掉（点在外面 / Esc）即视为取消挂起的批量删除，避免下次右键又冒出旧确认。
    if (scene != nullptr && batch_delete_pending_ && !ImGui::IsPopupOpen(kContextPopup)) {
        batch_delete_pending_ = false;
        batch_delete_indices_.clear();
    }
    if (scene != nullptr && ImGui::BeginPopup(kContextPopup)) {
        // 批量删除确认同样跨帧存活：待删快照可能已被撤销 / 增删弄失效，先校验再展示。
        if (batch_delete_pending_) {
            for (std::size_t index : batch_delete_indices_) {
                if (index >= scene->nodes.size()) {
                    batch_delete_pending_ = false;
                    batch_delete_indices_.clear();
                    break;
                }
            }
        }

        // 菜单跨帧存活，而节点列表可能在这期间变化（Delete 快捷键、撤销、切场景）。
        // context_node_ 是下标：不校验就会出现"右键最后一个节点 → 按 Delete → 菜单仍开着"
        // 时读 nodes[size] 的越界访问。
        const int node_count = static_cast<int>(scene->nodes.size());
        const bool has_node = context_node_ >= 0 && context_node_ < node_count;
        if (context_node_ >= 0 && !has_node) {
            context_node_ = -1;
            confirm_delete_ = false;
            delete_ref_count_ = 0;
        }

        if (batch_delete_pending_) {
            ImGui::TextColored(kDangerColor, "将删除 %zu 个节点，其中 %d 处跳转会失效",
                               batch_delete_indices_.size(), batch_delete_ref_count_);
            ImGui::Separator();
            if (ImGui::MenuItem("一并清空这些引用后删除")) commit_batch_delete(true);
            if (ImGui::MenuItem("仍要删除（保留无效引用）")) commit_batch_delete(false);
            ImGui::Separator();
            if (ImGui::MenuItem("取消")) {
                batch_delete_pending_ = false;
                batch_delete_indices_.clear();
            }
        } else if (confirm_delete_ && has_node) {
            ImGui::TextColored(kDangerColor,
                               "有 %d 处跳转指向此节点，删除后将变成无效引用",
                               delete_ref_count_);
            ImGui::Separator();
            if (ImGui::MenuItem("一并清空这些引用后删除")) {
                context.commands.dispatch(std::make_unique<core::RemoveNodeCommand>(
                    scene, static_cast<std::size_t>(context_node_), &context.selection, true));
                confirm_delete_ = false;
                context_node_ = -1;
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("仍要删除（保留无效引用）")) {
                context.commands.dispatch(std::make_unique<core::RemoveNodeCommand>(
                    scene, static_cast<std::size_t>(context_node_), &context.selection, false));
                confirm_delete_ = false;
                context_node_ = -1;
                ImGui::CloseCurrentPopup();
            }
            ImGui::Separator();
            if (ImGui::MenuItem("取消")) {
                confirm_delete_ = false;
            }
        } else {
            ImGui::TextDisabled(has_node ? "节点操作" : "画布操作");
            ImGui::Separator();
            if (ImGui::BeginMenu("新增节点")) {
                draw_new_node_items(scene, context, context_editor_x_, context_editor_y_,
                                    current_parent_id_);
                ImGui::EndMenu();
            }
            // 层级导航：进入子层（仅当被右键的节点有子节点时），或回到上一层。
            if (has_node) {
                const std::string ctx_id = scene->nodes[static_cast<std::size_t>(context_node_)].id;
                bool has_child = false;
                for (const gal::ir::Node& other : scene->nodes) {
                    if (other.parent_id == ctx_id) {
                        has_child = true;
                        break;
                    }
                }
                if (has_child && ImGui::MenuItem("进入此节点的子层")) {
                    enter_level(ctx_id);
                    ImGui::CloseCurrentPopup();
                }
            }
            if (!current_parent_id_.empty() && ImGui::MenuItem("返回上一层")) {
                const gal::ir::Node* parent = scene->find_node(current_parent_id_);
                enter_level(parent != nullptr ? parent->parent_id : std::string());
                ImGui::CloseCurrentPopup();
            }
            if (ImGui::MenuItem("重置视图")) {
                pan_x_ = 0.0f;
                pan_y_ = 0.0f;
                zoom_ = 1.0f;
            }
            // 多选时提供批量删除（走 RemoveNodesCommand，一条历史整体撤销）。
            const std::vector<std::size_t> selected = collect_selected_indices();
            if (selected.size() > 1) {
                ImGui::Separator();
                ImGui::TextDisabled("已选中 %zu 个节点", selected.size());
                ImGui::PushStyleColor(ImGuiCol_Text, kDangerColor);
                // NoAutoClosePopups：有待删引用时先在同一个菜单里弹确认。
                const bool delete_selected = ImGui::Selectable(
                    ("删除选中节点（" + std::to_string(selected.size()) + "）").c_str(),
                    false, ImGuiSelectableFlags_NoAutoClosePopups);
                ImGui::PopStyleColor();
                if (delete_selected) begin_batch_delete(selected);
            }
            if (has_node) {
                ImGui::Separator();
                const std::size_t index = static_cast<std::size_t>(context_node_);
                const std::string node_id = scene->nodes[index].id;
                if (ImGui::MenuItem("从此节点开始运行", "F6")) {
                    // 立刻进入游戏模式，先关菜单避免回到编辑器时弹窗残留。
                    ImGui::CloseCurrentPopup();
                    if (run_from_node_) run_from_node_(scene->id, node_id);
                }
                if (ImGui::MenuItem("复制此节点", "Ctrl+D")) {
                    dispatch_duplicate_node(*scene, index, context);
                }
                // 添加子节点：落到被右键节点下方偏移一点的位置，并把它设为当前节点的孩子。
                if (ImGui::MenuItem("添加子节点")) {
                    const gal::ir::Node& parent = scene->nodes[index];
                    dispatch_add_node(scene, context, gal::ir::ActionType::Say,
                                      parent.editor_x + 48.0f, parent.editor_y + kNodeHeight + 32.0f,
                                      parent.id);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::PushStyleColor(ImGuiCol_Text, kDangerColor);
                // 用 Selectable 并保持弹窗打开，以便在同一个菜单里展示引用警告。
                const bool delete_clicked = ImGui::Selectable(
                    "删除此节点", false, ImGuiSelectableFlags_NoAutoClosePopups);
                ImGui::PopStyleColor();
                if (delete_clicked) {
                    delete_ref_count_ = gal::ir::count_references(*scene, node_id, context_node_);
                    if (delete_ref_count_ > 0) {
                        confirm_delete_ = true;
                    } else {
                        context.commands.dispatch(std::make_unique<core::RemoveNodeCommand>(
                            scene, index, &context.selection, false));
                        // 删完必须关菜单：菜单保持打开时，下一次点击会作用到"顶上来的
                        // 那个节点"（同一个下标，已经是另一个节点了）。
                        context_node_ = -1;
                        ImGui::CloseCurrentPopup();
                    }
                }
            }
        }
        ImGui::EndPopup();
    }

    // ---- 剧本导入弹窗（大量对话工作流，第 3 档）----
    // 粘贴 `角色：台词` 文本 -> 每行生成一个 Say 节点 -> 顺序 Jump 连线 -> 可选归入新组。
    // 全程走命令总线（AddNodeCommand / AppendActionCommand / SetActionFieldCommand /
    // SetNodesParentCommand），整批可撤销。归入新组时顶层只显示一个"分组"节点，双击进组。
    if (ImGui::BeginPopupModal(kScriptImportPopup, nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextUnformatted("每行一条对白，格式：角色：台词（中英文冒号均可）");
        ImGui::TextDisabled("空行 / # 开头的注释会被跳过；无冒号的行当作旁白。");
        ImGui::Separator();

        // 多行输入缓冲（跨帧保留，关闭弹窗不清，方便反复调整再生成）。
        ImGui::InputTextMultiline("##script_text", &script_text_, ImVec2(520.0f, 260.0f));

        const std::vector<core::ParsedLine> parsed =
            scene == nullptr ? std::vector<core::ParsedLine>{}
                             : core::parse_script_lines(script_text_);
        ImGui::Text("解析出 %d 条对白", static_cast<int>(parsed.size()));

        ImGui::Checkbox("归入新建分组（顶层只显示组，双击进组看细节）",
                        &script_import_into_group_);

        const bool can_import = scene != nullptr && !parsed.empty();
        if (!can_import) ImGui::BeginDisabled();
        if (ImGui::Button("生成节点", ImVec2(120.0f, 0.0f)) && can_import) {
            import_script_nodes(context, parsed);
            ImGui::CloseCurrentPopup();
        }
        if (!can_import) ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("清空", ImVec2(80.0f, 0.0f))) {
            script_text_.clear();
        }
        ImGui::EndPopup();
    }
}

// ---- 剧本导入（大量对话工作流，第 3 档）----
// 把解析好的对白批量生成 Say 节点：每条对白一个节点，相邻节点用 Jump 顺序连成主线，
// 可选把整批收进一个新建的"分组"节点下（顶层只显示组，双击进组看细节）。
//
// 全程走命令总线（AddNodeCommand / AppendActionCommand / SetActionFieldCommand），
// 整批可撤销。节点按 5 列网格铺开，落在画布当前视图中心附近。
//
// 注意：生成的 Say 节点不带 End 收口，末节点也不连下一跳——留给作者手动接分支/结局，
// 避免导入即"锁死"成一条直线无法改。
void NodeGraphPanel::import_script_nodes(core::AppContext& context,
                                         const std::vector<core::ParsedLine>& lines) {
    gal::ir::Scene* scene = current_scene(context);
    if (scene == nullptr || lines.empty()) return;

    // 生成起点：当前视图中心（canvas_w_/canvas_h_ 是上一帧画布尺寸）。
    const float origin_x = canvas_w_ * 0.5f / zoom_ - pan_x_ - kNodeWidth * 0.5f;
    const float origin_y = canvas_h_ * 0.5f / zoom_ - pan_y_ - kNodeHeight * 0.5f;

    // 可选：建一个"分组"容器节点，整批 Say 挂它下面。复用 create_group_node
    // （与成组共用同一套"造组 + diff 出新增 id"逻辑，不重复）。
    std::string group_id;
    if (script_import_into_group_) {
        group_id = create_group_node(*scene, context, current_parent_id_,
                                     ImVec2(origin_x, origin_y - kNodeHeight - 32.0f));
    }

    // 批量建 Say 节点：按 5 列网格铺开。
    constexpr int kCols = 5;
    constexpr float kGridGapX = 48.0f;
    constexpr float kGridGapY = 32.0f;
    const std::size_t base = scene->nodes.size(); // 新节点从这条下标起 append
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const int col = static_cast<int>(i % kCols);
        const int row = static_cast<int>(i / kCols);
        const float x = origin_x + static_cast<float>(col) * (kNodeWidth + kGridGapX);
        const float y = origin_y + static_cast<float>(row) * (kNodeHeight + kGridGapY);

        gal::ir::Node node = core::make_node(gal::ir::ActionType::Say, *scene, x, y);
        node.parent_id = group_id; // 不归组时 group_id 为空 = 顶层
        node.actions.front().speaker = lines[i].speaker;
        node.actions.front().text = lines[i].text;
        node.title = lines[i].speaker.empty() ? std::string("旁白") : lines[i].speaker;
        context.commands.dispatch(std::make_unique<core::AddNodeCommand>(scene, std::move(node),
                                                                        &context.selection));
    }

    // 相邻节点顺序连线：给每个非末节点补一条 Jump 指向下一个节点。
    // 两步命令（先插空 Jump 到收口指令前，再写 target_node），与手动连线同一套、可撤销。
    for (std::size_t i = base; i + 1 < scene->nodes.size() && i < base + lines.size() - 1; ++i) {
        append_jump_and_link(context, *scene, i, i + 1);
    }
}

} // namespace gal::editor::ui_imgui
