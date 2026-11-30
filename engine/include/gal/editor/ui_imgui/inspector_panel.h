#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/set_field_command.h"
#include "gal/editor/panel/panel.h"
#include "gal/editor/ui/inspector_model.h"
#include "gal/editor/ui_imgui/widgets.h"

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

private:
    void draw_row(core::AppContext& context, const ui::InspectorRow& row);

    ComponentViewProvider* provider_ = nullptr;
    const ui::ExpressionEvaluator* evaluator_ = nullptr;
    std::string search_;
};

} // namespace gal::editor::ui_imgui
