#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/set_field_command.h"
#include "gal/editor/panel/panel.h"
#include "gal/editor/ui/inspector_model.h"
#include "gal/editor/ui_imgui/widgets.h"
#include "gal/editor/ui_imgui/widgets_asset.h"

#include <string>
#include <vector>

namespace gal::editor::ui_imgui {

// 文档层实现该接口，把选区实体映射为可检查的组件视图，并给出可写句柄。
class ComponentViewProvider {
public:
    virtual ~ComponentViewProvider() = default;

    virtual std::vector<ui::ComponentView> views_for(const std::vector<core::EntityId>& ids) = 0;
    virtual core::IEditable* editable_for(core::EntityId id) = 0;
};

// 属性检查器：视图模型由核心层算好，这里只负责渲染与提交编辑意图。
class InspectorPanel : public panel::Panel {
public:
    InspectorPanel(ComponentViewProvider* provider, const ui::ExpressionEvaluator& evaluator);

    panel::PanelId id() const override { return panel::PanelId::Inspector; }
    std::string_view title() const override { return "属性"; }
    void draw(core::AppContext& context) override;

    // 注入资源上下文：工程数据用于缺失检测（id 是否在资源表里），缩略图回调用于
    // 解码图片预览。宿主在注册面板后调用；未注入时 asset_ref 字段降级为普通文本。
    void set_resource_context(const gal::ir::Project* project,
                              AssetThumbnailLookup thumbnail);

private:
    void draw_row(core::AppContext& context, const ui::InspectorRow& row);

    ComponentViewProvider* provider_ = nullptr;
    const ui::ExpressionEvaluator* evaluator_ = nullptr;
    std::string search_;

    // 资源字段（asset_ref）所需上下文，见 set_resource_context。不持有工程数据。
    const gal::ir::Project* resource_project_ = nullptr;
    AssetThumbnailLookup thumbnail_;
};

} // namespace gal::editor::ui_imgui
