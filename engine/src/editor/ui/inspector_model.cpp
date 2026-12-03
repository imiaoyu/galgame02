#include "gal/editor/ui/inspector_model.h"

#include <algorithm>
#include <cctype>

namespace gal::editor::ui {
namespace {

std::string lower(const std::string& text) {
    std::string result = text;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return result;
}

bool contains_folded(const std::string& haystack, const std::string& needle_lower) {
    if (needle_lower.empty()) return true;
    return lower(haystack).find(needle_lower) != std::string::npos;
}

void fill_scope(const ComponentView& view, ExpressionScope* scope) {
    for (const auto& kv : view.fields) {
        switch (kv.second.type()) {
            case gal::ir::ValueType::Bool:
                scope->set_bool(kv.first, kv.second.as_bool());
                break;
            case gal::ir::ValueType::Int:
                scope->set_number(kv.first, static_cast<double>(kv.second.as_int()));
                break;
            case gal::ir::ValueType::Float:
                scope->set_number(kv.first, kv.second.as_float());
                break;
            case gal::ir::ValueType::String:
                scope->set_string(kv.first, kv.second.as_string());
                break;
            default:
                break;
        }
    }
}

} // namespace

InspectorModelBuilder::InspectorModelBuilder(const gal::ir::MetaRegistry& meta,
                                             const ExpressionEvaluator& evaluator)
    : meta_(meta), evaluator_(evaluator) {}

std::string InspectorModelBuilder::resolve_drawer(const gal::ir::FieldMeta& field) {
    if (!field.custom_editor.empty()) return field.custom_editor;

    // B-03 drawer 注册表：FieldType -> drawer 名的表驱动映射，取代手写 switch。
    // 新增字段类型只需在表里加一行（或注册自定义 drawer），不必改控制流。
    // String 特例（multiline -> text_multiline）在表外单独处理，因为它依赖字段标志而非类型本身。
    struct DrawerEntry {
        gal::ir::FieldType type;
        const char* drawer;
    };
    static constexpr DrawerEntry kDrawerTable[] = {
        {gal::ir::FieldType::Bool, "bool"},
        {gal::ir::FieldType::Int, "int"},
        {gal::ir::FieldType::Float, "float"},
        {gal::ir::FieldType::Enum, "enum"},
        {gal::ir::FieldType::Vec2, "vec2"},
        {gal::ir::FieldType::Vec3, "vec3"},
        {gal::ir::FieldType::Vec4, "vec4"},
        {gal::ir::FieldType::Color, "color"},
        {gal::ir::FieldType::AssetRef, "asset_ref"},
        {gal::ir::FieldType::NodeRef, "node_ref"},
        {gal::ir::FieldType::LocalizedText, "localized_text"},
        {gal::ir::FieldType::Array, "array"},
        {gal::ir::FieldType::Map, "map"},
        {gal::ir::FieldType::StructRef, "struct"},
        {gal::ir::FieldType::Curve, "curve"},
        {gal::ir::FieldType::Expression, "expression"},
        {gal::ir::FieldType::ResourcePath, "resource_path"},
    };

    if (field.type.kind == gal::ir::FieldType::String) {
        return field.multiline ? "text_multiline" : "text";
    }
    for (const DrawerEntry& entry : kDrawerTable) {
        if (entry.type == field.type.kind) return entry.drawer;
    }
    return "text"; // 未知类型兜底
}

InspectorModel InspectorModelBuilder::build(const std::vector<ComponentView>& objects,
                                            const std::string& search) const {
    InspectorModel model;
    if (objects.empty()) return model;

    const gal::ir::ComponentMeta* meta = meta_.find(objects.front().type_name);
    if (meta == nullptr) return model;

    model.total_fields = meta->fields.size();

    ExpressionScope scope;
    fill_scope(objects.front(), &scope);

    const std::string search_lower = lower(search);

    for (const auto& field : meta->fields) {
        bool visible = true;
        bool enabled = true;
        evaluator_.evaluate(field.visible_if, scope, &visible);
        evaluator_.evaluate(field.enable_if, scope, &enabled);
        if (!visible) continue;

        if (!search_lower.empty() &&
            !contains_folded(field.name, search_lower) &&
            !contains_folded(field.label, search_lower) &&
            !contains_folded(field.group, search_lower)) {
            continue;
        }

        InspectorRow row;
        row.meta = &field;
        row.visible = visible;
        row.enabled = enabled;
        row.deprecated = field.deprecated;
        row.drawer = resolve_drawer(field);

        const auto it = objects.front().fields.find(field.name);
        if (it != objects.front().fields.end()) row.value = it->second;
        else row.missing = true; // 元数据有字段、对象无承载者（如节点没有 Say）

        for (std::size_t i = 1; i < objects.size(); ++i) {
            const auto other = objects[i].fields.find(field.name);
            if (other == objects[i].fields.end()) {
                row.mixed = true;
                break;
            }
            if (row.value != other->second) {
                row.mixed = true;
                break;
            }
        }

        model.rows.push_back(std::move(row));
    }

    model.shown_fields = model.rows.size();
    return model;
}

} // namespace gal::editor::ui
