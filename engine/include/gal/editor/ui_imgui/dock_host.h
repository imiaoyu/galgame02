#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/panel/panel_registry.h"

#include "imgui.h"

#include <functional>
#include <string>

namespace gal::editor::ui_imgui {

// 停靠宿主：负责建立默认停靠布局，并按注册表逐帧绘制面板。
// 面板本身不知道 ImGui 的存在，这里是唯一把二者缝在一起的地方。
class DockHost {
public:
    explicit DockHost(panel::PanelRegistry& registry) : registry_(registry) {}

    // 首次帧调用：建立 ImGui dock 节点树
    void build_layout();

    // 无菜单栏的便捷重载：委托给带回调的版本
    void draw(core::AppContext& context);

    // 完整绘制：在主窗口 Begin 内依次绘制菜单栏 -> DockSpace -> 面板，最后 End。
    // draw_menu_bar 会在主窗口的菜单栏上下文中执行，可传空回调。
    void draw(core::AppContext& context, const std::function<void()>& draw_menu_bar);

    bool layout_built() const { return layout_built_; }

    // 面板窗口名（ImGui 用它做 dock 绑定，需要全局唯一）
    static std::string window_name(const panel::Panel& panel);

private:
    panel::PanelRegistry& registry_;
    bool layout_built_ = false;
};

} // namespace gal::editor::ui_imgui
