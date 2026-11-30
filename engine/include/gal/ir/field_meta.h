#pragma once

#include "gal/ir/value.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace gal::ir {

// 字段类型。IDL 里写成 16 种形式（vec2/vec3/vec4 共用一种写法），落到枚举是 18 个值。
enum class FieldType {
    Bool,
    Int,
    Float,
    String,
    Enum,
    Vec2,
    Vec3,
    Vec4,
    Color,
    AssetRef,
    NodeRef,
    LocalizedText,
    Array,
    Map,
    StructRef,
    Curve,
    Expression,
    ResourcePath
};

struct TypeRef {
    FieldType kind = FieldType::Bool;
    std::string name;                     // enum / struct 类型名
    std::shared_ptr<TypeRef> element;     // array / map 的值类型
    std::shared_ptr<TypeRef> key;         // map 的键类型

    bool operator==(const TypeRef& other) const;
    bool operator!=(const TypeRef& other) const { return !(*this == other); }
};

// 字段元数据：由 .irdef 经 codegen 产出，是 Inspector 唯一的字段真相源。
struct FieldMeta {
    std::string name;
    std::string label;
    std::string tooltip;
    std::string group = "常规";
    int order = 0;
    TypeRef type;
    bool readonly = false;
    bool deprecated = false;
    bool multiline = false;
    std::optional<Scalar> default_value;
    std::optional<double> min;
    std::optional<double> max;
    std::optional<double> step;
    int precision = 2;
    std::string file_filter = "*";
    std::string asset_type_filter;
    std::vector<std::string> enum_values;
    std::string custom_editor;
    std::string visible_if = "true";
    std::string enable_if = "true";
};

struct ComponentMeta {
    std::string type_name;
    std::vector<FieldMeta> fields; // 按 group / order 稳定排序

    const FieldMeta* find(const std::string& field_name) const;
};

// 组件元数据注册表。IR 定义变更后由 codegen 重新生成。
class MetaRegistry {
public:
    void add(ComponentMeta meta);
    const ComponentMeta* find(std::string_view type_name) const;
    std::vector<const ComponentMeta*> all() const;
    std::size_t size() const { return components_.size(); }

private:
    std::map<std::string, ComponentMeta> components_;
};

} // namespace gal::ir
