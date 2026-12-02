#include "gal/editor/ui_imgui/inspector_panel.h"

#include "imgui.h"
#include "imgui_stdlib.h"

namespace gal::editor::ui_imgui {
namespace {

std::string label_of(const gal::ir::FieldMeta& field) {
    // "@key" 形式暂按原样显示，接入 i18n 后再替换
    return field.label.empty() ? field.name : field.label;
}

} // namespace

InspectorPanel::InspectorPanel(ComponentViewProvider* provider, const ui::ExpressionEvaluator& evaluator)
    : provider_(provider), evaluator_(&evaluator) {}

void InspectorPanel::set_resource_context(const gal::ir::Project* project,
                                          AssetThumbnailLookup thumbnail) {
    resource_project_ = project;
    thumbnail_ = std::move(thumbnail);
}

void InspectorPanel::draw(core::AppContext& context) {
    Ui ui(context.theme);

    if (provider_ == nullptr) {
        ui.text_disabled("尚未接入文档层：属性面板为空实现");
        return;
    }

    const std::vector<core::EntityId>& selected = context.selection.ids();
    if (selected.empty()) {
        ui.text_secondary("未选中对象");
        return;
    }

    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::InputTextWithHint("##inspector_search", "搜索字段…", &search_)) {
        // 搜索词只影响视图模型，无需触发其他逻辑
    }

    const std::vector<ui::ComponentView> views = provider_->views_for(selected);
    if (views.empty()) {
        ui.text_secondary("选区对象没有可检查的组件");
        return;
    }

    ui::InspectorModelBuilder builder(context.meta, *evaluator_);
    const ui::InspectorModel model = builder.build(views, search_);

    std::string current_group;
    for (const auto& row : model.rows) {
        if (row.meta == nullptr) continue;
        if (row.meta->group != current_group) {
            current_group = row.meta->group;
            ui.section(current_group);
        }
        draw_row(context, row);
    }

    if (model.shown_fields == 0) {
        ui.text_disabled("没有匹配的字段");
    }
}

void InspectorPanel::draw_row(core::AppContext& context, const ui::InspectorRow& row) {
    const gal::ir::FieldMeta& field = *row.meta;
    Ui ui(context.theme);

    // 同一面板里每个字段都叫 "##value"，不加作用域会互相抢 ID：
    // 在某一行为里敲字，ImGui 会把状态串到同名控件上（表现为"输入串行"）。
    ImGui::PushID(field.name.c_str());

    // 有元数据不代表有写入口：provider 拿不到可写句柄时（节点已删除、纯只读视图），
    // 控件必须置灰，否则看起来能改、键入却被丢弃，用户会以为编辑器坏了。
    bool has_target = false;
    for (core::EntityId id : context.selection.ids()) {
        if (provider_->editable_for(id) != nullptr) {
            has_target = true;
            break;
        }
    }

    const std::string label = label_of(field);
    // missing（对象上没有该字段的承载者）与只读/停用一样不可编辑，
    // 否则控件看起来能改、写入却被 set_field 静默丢弃（审查 B-06）。
    const bool editable = row.enabled && !field.readonly && !row.deprecated && !row.missing
        && has_target;

    if (row.missing) {
        ui.property_label(label, false);
        ImGui::BeginDisabled();
        ImGui::TextDisabled("（对象无此字段）");
        ImGui::EndDisabled();
        ImGui::PopID();
        return;
    }

    ui.property_label(label, editable);
    if (!editable) {
        ImGui::BeginDisabled();
    }

    bool changed = false;
    if (row.drawer == "bool") {
        bool value = row.value.as_bool();
        changed = ImGui::Checkbox("##value", &value);
        if (changed) {
            for (core::EntityId id : context.selection.ids()) {
                if (core::IEditable* target = provider_->editable_for(id)) {
                    context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                        target, field.name, gal::ir::Value(value)));
                }
            }
        }
    } else if (row.drawer == "int" || row.drawer == "float") {
        if (row.drawer == "int") {
            int value = static_cast<int>(row.value.as_int());
            changed = ImGui::InputInt("##value", &value);
            if (changed) {
                for (core::EntityId id : context.selection.ids()) {
                    if (core::IEditable* target = provider_->editable_for(id)) {
                        context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                            target, field.name, gal::ir::Value(static_cast<int64_t>(value))));
                    }
                }
            }
        } else {
            float value = static_cast<float>(row.value.as_float());
            changed = ImGui::InputFloat("##value", &value);
            if (changed) {
                for (core::EntityId id : context.selection.ids()) {
                    if (core::IEditable* target = provider_->editable_for(id)) {
                        context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                            target, field.name, gal::ir::Value(static_cast<double>(value))));
                    }
                }
            }
        }
    } else if (row.drawer == "asset_ref") {
        // 资源引用字段：拖拽赋值 + 缩略图预览 + 缺失提示（与剧情编辑/角色面板共用控件）。
        // 未注入资源上下文时降级为普通文本，保证字段仍可编辑、可撤销。
        std::string value = row.value.as_string();
        if (resource_project_ == nullptr) {
            changed = ImGui::InputText("##value", &value);
        } else {
            changed = asset_ref_field(label.c_str(), &value, *resource_project_,
                                      thumbnail_, "##value");
        }
        if (changed) {
            for (core::EntityId id : context.selection.ids()) {
                if (core::IEditable* target = provider_->editable_for(id)) {
                    context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                        target, field.name, gal::ir::Value(value)));
                }
            }
        }
    } else if (row.drawer == "text" || row.drawer == "text_multiline" ||
               row.drawer == "localized_text") {
        // localized_text 的专属 drawer（语言切换）尚未实现，先降级到文本输入，
        // 保证示例 Demo 的字段全部可编辑、可撤销。
        std::string value = row.value.as_string();
        if (row.drawer == "text_multiline" || row.drawer == "localized_text") {
            changed = ImGui::InputTextMultiline("##value", &value, ImVec2(-1.0f, 64.0f));
        } else {
            changed = ImGui::InputText("##value", &value);
        }
        if (changed) {
            for (core::EntityId id : context.selection.ids()) {
                if (core::IEditable* target = provider_->editable_for(id)) {
                    context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                        target, field.name, gal::ir::Value(value)));
                }
            }
        }
    } else if (row.drawer == "enum") {
        // 空 enum 列表传给 ImGui::Combo 会在 Items_ArrayGetter 里对 null 数据 items[0] 越界读，
        // 因此先判空，降级为禁用占位（元数据缺 enum_values 时不应崩溃）。
        if (field.enum_values.empty()) {
            ImGui::TextDisabled("（无选项）");
        } else {
            int current = 0;
            for (std::size_t i = 0; i < field.enum_values.size(); ++i) {
                if (field.enum_values[i] == row.value.as_string()) {
                    current = static_cast<int>(i);
                    break;
                }
            }
            std::vector<const char*> items;
            items.reserve(field.enum_values.size());
            for (const auto& value : field.enum_values) items.push_back(value.c_str());
            changed = ImGui::Combo("##value", &current, items.data(),
                                   static_cast<int>(items.size()));
            if (changed && current >= 0
                && current < static_cast<int>(field.enum_values.size())) {
                for (core::EntityId id : context.selection.ids()) {
                    if (core::IEditable* target = provider_->editable_for(id)) {
                        context.commands.dispatch(std::make_unique<core::SetFieldCommand>(
                            target, field.name,
                            gal::ir::Value(
                                field.enum_values[static_cast<std::size_t>(current)])));
                    }
                }
            }
        }
    } else {
        ImGui::TextDisabled("[待实现 drawer: %s]", row.drawer.c_str());
    }

    if (!editable) {
        ImGui::EndDisabled();
    }
    if (row.mixed) {
        ImGui::SameLine();
        ImGui::TextDisabled("(多选值不一致)");
    }

    ImGui::PopID();
}

} // namespace gal::editor::ui_imgui
