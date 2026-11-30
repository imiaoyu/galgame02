#pragma once

#include "gal/editor/core/app_context.h"

#include <string>
#include <string_view>

namespace gal::editor::panel {

enum class PanelId {
    ProjectTree,
    NodeGraph,
    StageCanvas,
    AssetBrowser,
    DialogueTable,
    // 角色设定：集中管理工程角色（id/显示名/颜色/立绘/描述），并对白说话人下拉从这里取候选。
    Characters,
    Inspector,
    // 界面设计器：可视化调整对话框 / 姓名框 / 对白区 / 选项组 / 推进提示的几何与配色。
    // 数据直接落在 project.ui（gal::ui::UiLayout），与舞台预览 tab 并存。
    UiDesigner,
    Validation,
    // TODO(B-06): 本地化面板仅占枚举槽位，尚未实现（依赖组件化模型提供稳定文本 key）。
    Localization,
    Console,
    // TODO(B-07): 发布面板仅占枚举槽位。底层导出管线（D-01）已完成，面板本身仍是「选目录 → 调导出脚本」的薄壳，待做。
    Publish
};

enum class DockSlot { Left, Right, Bottom, Center, Top };

// 停靠布局规格：属于数据而非 UI 行为，便于持久化与"恢复默认布局"
struct DockArea {
    PanelId panel = PanelId::Inspector;
    DockSlot slot = DockSlot::Right;
    float ratio = 0.28f;
};

// 面板基类。刻意不引用 ImGui 类型——面板只描述"画什么"，
// 具体怎么画由 ui_imgui 适配层决定。
class Panel {
public:
    virtual ~Panel() = default;

    virtual PanelId id() const = 0;
    virtual std::string_view title() const = 0;

    virtual void on_mount(core::AppContext& context) { (void)context; }
    virtual void on_unmount(core::AppContext& context) { (void)context; }
    virtual void on_selection_changed(core::AppContext& context) { (void)context; }

    virtual void draw(core::AppContext& context) = 0;

    bool visible() const { return visible_; }
    void set_visible(bool visible) { visible_ = visible; }

    const DockArea& area() const { return area_; }
    void set_area(const DockArea& area) { area_ = area; }

private:
    bool visible_ = true;
    DockArea area_{};
};

} // namespace gal::editor::panel
