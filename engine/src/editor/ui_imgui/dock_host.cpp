#include "gal/editor/ui_imgui/dock_host.h"

#include "imgui_internal.h" // DockBuilder 系列属于内部 API

#include <map>
#include <string>
#include <vector>

namespace gal::editor::ui_imgui {
namespace {

// DockSpace() 与 DockBuilder 必须共用同一个稳定的根节点 ID。
// 使用固定常量而非 ImGui::GetID()，避免 build_layout() 在窗口上下文之外被调用时
// 因 ID 栈不稳定而取到不同的值。
constexpr ImGuiID kRootDockId = 0x9E3779B9u;

// 宿主主窗口名：### 之后是稳定 ID，显示标题与 ImGui ID 分离。
constexpr const char* kHostWindowName = "Galgame Editor###gal_dock_host";

// 自顶向下切分：先 Bottom/Top 整条，再 Left/Right，Center 留在中间。
// 这样 Bottom 占据底部整条，而不是只占右侧残余。
constexpr panel::DockSlot kSplitOrder[] = {
    panel::DockSlot::Bottom,
    panel::DockSlot::Top,
    panel::DockSlot::Left,
    panel::DockSlot::Right,
};

ImGuiID split_for_slot(ImGuiID node, panel::DockSlot slot, float ratio, ImGuiID* remaining) {
    ImGuiDir dir = ImGuiDir_Left;
    switch (slot) {
        case panel::DockSlot::Left: dir = ImGuiDir_Left; break;
        case panel::DockSlot::Right: dir = ImGuiDir_Right; break;
        case panel::DockSlot::Bottom: dir = ImGuiDir_Down; break;
        case panel::DockSlot::Top: dir = ImGuiDir_Up; break;
        case panel::DockSlot::Center: dir = ImGuiDir_None; break;
    }
    if (dir == ImGuiDir_None) {
        *remaining = node;
        return node;
    }
    ImGuiID split = ImGui::DockBuilderSplitNode(node, dir, ratio, nullptr, remaining);
    return split;
}

} // namespace

std::string DockHost::window_name(const panel::Panel& panel) {
    return std::string(panel.title()) + "###gal_" + std::to_string(static_cast<int>(panel.id()));
}

void DockHost::build_layout() {
    ImGui::DockBuilderRemoveNode(kRootDockId);
    ImGui::DockBuilderAddNode(kRootDockId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(kRootDockId, ImGui::GetMainViewport()->WorkSize);

    // 每个停靠区只切一次，切分比例取该区第一个面板的规格
    std::map<panel::DockSlot, float> slot_ratios;
    for (const auto& panel : registry_.panels()) {
        slot_ratios.emplace(panel->area().slot, panel->area().ratio);
    }

    // 按明确顺序自顶向下切分；同一停靠区的多个面板绑定到同一节点
    std::map<panel::DockSlot, ImGuiID> slot_nodes;
    ImGuiID center = kRootDockId;
    for (panel::DockSlot slot : kSplitOrder) {
        const auto it = slot_ratios.find(slot);
        if (it == slot_ratios.end()) continue;
        ImGuiID remaining = center;
        const ImGuiID node = split_for_slot(center, slot, it->second, &remaining);
        center = remaining;
        slot_nodes.emplace(slot, node);
    }
    slot_nodes.emplace(panel::DockSlot::Center, center);

    for (const auto& panel : registry_.panels()) {
        const auto it = slot_nodes.find(panel->area().slot);
        ImGui::DockBuilderDockWindow(window_name(*panel).c_str(), it->second);
    }

    ImGui::DockBuilderFinish(kRootDockId);
    layout_built_ = true;
}

void DockHost::draw(core::AppContext& context) {
    draw(context, {});
}

void DockHost::draw(core::AppContext& context, const std::function<void()>& draw_menu_bar) {
    ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->WorkPos);
    ImGui::SetNextWindowSize(viewport->WorkSize);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar
        | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoResize
        | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_NoBringToFrontOnFocus
        | ImGuiWindowFlags_NoNavFocus
        | ImGuiWindowFlags_MenuBar;

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin(kHostWindowName, nullptr, flags);
    ImGui::PopStyleVar();

    // 菜单栏挂在宿主主窗口的 MenuBar 上下文内
    if (draw_menu_bar) draw_menu_bar();

    // 先提交 DockSpace，首次布局构建放在同一帧、面板 Begin 之前
    ImGui::DockSpace(kRootDockId, ImVec2(0.0f, 0.0f), ImGuiDockNodeFlags_None);
    if (!layout_built_) build_layout();

    for (const auto& panel : registry_.panels()) {
        if (!panel->visible()) continue;

        const std::string name = window_name(*panel);
        ImGui::Begin(name.c_str());
        panel->draw(context);
        ImGui::End();
    }

    ImGui::End();
}

} // namespace gal::editor::ui_imgui
