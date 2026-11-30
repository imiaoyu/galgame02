#include "gal/ir/field_meta.h"
#include "gal/ir/value.h"

#include <algorithm>
#include <cmath>

namespace gal::ir {

// ---------------------------------------------------------------- Value

Value::Value(bool v) : type_(ValueType::Bool), scalar_(v) {}
Value::Value(int64_t v) : type_(ValueType::Int), scalar_(v) {}
Value::Value(double v) : type_(ValueType::Float), scalar_(v) {}
Value::Value(std::string v) : type_(ValueType::String), scalar_(std::move(v)) {}
Value::Value(const char* v) : type_(ValueType::String), scalar_(std::string(v ? v : "")) {}

Value Value::make_array() {
    Value v;
    v.type_ = ValueType::Array;
    return v;
}

Value Value::make_map() {
    Value v;
    v.type_ = ValueType::Map;
    return v;
}

Value Value::make_struct() {
    Value v;
    v.type_ = ValueType::StructRef;
    return v;
}

bool Value::as_bool(bool fallback) const {
    if (const bool* b = std::get_if<bool>(&scalar_)) return *b;
    if (const int64_t* i = std::get_if<int64_t>(&scalar_)) return *i != 0;
    if (const double* d = std::get_if<double>(&scalar_)) return *d != 0.0;
    return fallback;
}

int64_t Value::as_int(int64_t fallback) const {
    if (const int64_t* i = std::get_if<int64_t>(&scalar_)) return *i;
    if (const double* d = std::get_if<double>(&scalar_)) return static_cast<int64_t>(*d);
    if (const bool* b = std::get_if<bool>(&scalar_)) return *b ? 1 : 0;
    return fallback;
}

double Value::as_float(double fallback) const {
    if (const double* d = std::get_if<double>(&scalar_)) return *d;
    if (const int64_t* i = std::get_if<int64_t>(&scalar_)) return static_cast<double>(*i);
    if (const bool* b = std::get_if<bool>(&scalar_)) return *b ? 1.0 : 0.0;
    return fallback;
}

std::string Value::as_string(const std::string& fallback) const {
    if (const std::string* s = std::get_if<std::string>(&scalar_)) return *s;
    return fallback;
}

std::size_t Value::size() const {
    if (type_ == ValueType::Array) return items_.size();
    if (type_ == ValueType::Map || type_ == ValueType::StructRef) return members_.size();
    return 0;
}

const ValuePtr& Value::at(std::size_t index) const {
    static const ValuePtr kNull;
    if (index >= items_.size()) return kNull;
    return items_[index];
}

ValuePtr Value::at(std::size_t index) {
    if (type_ != ValueType::Array) type_ = ValueType::Array;
    while (items_.size() <= index) items_.push_back(std::make_shared<Value>());
    return items_[index];
}

const ValuePtr* Value::find(const std::string& key) const {
    const auto it = members_.find(key);
    if (it == members_.end()) return nullptr;
    return &it->second;
}

ValuePtr Value::member(const std::string& key) {
    if (type_ != ValueType::StructRef && type_ != ValueType::Map) type_ = ValueType::StructRef;
    const auto it = members_.find(key);
    if (it != members_.end()) return it->second;
    auto created = std::make_shared<Value>();
    members_.emplace(key, created);
    return created;
}

void Value::set_member(const std::string& key, Value value) {
    if (type_ != ValueType::StructRef && type_ != ValueType::Map) type_ = ValueType::StructRef;
    auto& slot = members_[key];
    if (!slot) slot = std::make_shared<Value>();
    *slot = std::move(value);
}

void Value::push_back(Value value) {
    if (type_ != ValueType::Array) type_ = ValueType::Array;
    items_.push_back(std::make_shared<Value>(std::move(value)));
}

bool Value::operator==(const Value& other) const {
    if (type_ != other.type_) return false;
    if (type_ == ValueType::Bool) return as_bool() == other.as_bool();
    if (type_ == ValueType::Int) return as_int() == other.as_int();
    if (type_ == ValueType::Float) return std::fabs(as_float() - other.as_float()) < 1e-9;
    if (type_ == ValueType::String) return as_string() == other.as_string();
    if (type_ == ValueType::Vec2 || type_ == ValueType::Vec3 || type_ == ValueType::Vec4 ||
        type_ == ValueType::Color) {
        const Vec4 a = vec_;
        const Vec4 b = other.vec_;
        return std::fabs(a.x - b.x) < 1e-6 && std::fabs(a.y - b.y) < 1e-6 &&
               std::fabs(a.z - b.z) < 1e-6 && std::fabs(a.w - b.w) < 1e-6;
    }
    if (type_ == ValueType::Array) {
        if (items_.size() != other.items_.size()) return false;
        for (std::size_t i = 0; i < items_.size(); ++i) {
            if (!items_[i] || !other.items_[i]) return false;
            if (*items_[i] != *other.items_[i]) return false;
        }
        return true;
    }
    if (type_ == ValueType::Map || type_ == ValueType::StructRef) {
        if (members_.size() != other.members_.size()) return false;
        for (const auto& kv : members_) {
            const auto it = other.members_.find(kv.first);
            if (it == other.members_.end()) return false;
            if (!kv.second || !it->second) return false;
            if (*kv.second != *it->second) return false;
        }
        return true;
    }
    return true;
}

// ------------------------------------------------------------- TypeRef

bool TypeRef::operator==(const TypeRef& other) const {
    if (kind != other.kind || name != other.name) return false;
    const bool element_equal = (element == nullptr && other.element == nullptr) ||
                               (element != nullptr && other.element != nullptr && *element == *other.element);
    if (!element_equal) return false;
    const bool key_equal = (key == nullptr && other.key == nullptr) ||
                           (key != nullptr && other.key != nullptr && *key == *other.key);
    return key_equal;
}

// --------------------------------------------------------- FieldMeta

const FieldMeta* ComponentMeta::find(const std::string& field_name) const {
    for (const auto& field : fields) {
        if (field.name == field_name) return &field;
    }
    return nullptr;
}

// -------------------------------------------------------- MetaRegistry

void MetaRegistry::add(ComponentMeta meta) {
    // 稳定排序：先按 group，再按 order，最后按声明序兜底
    std::stable_sort(meta.fields.begin(), meta.fields.end(),
                     [](const FieldMeta& a, const FieldMeta& b) {
                         if (a.group != b.group) return a.group < b.group;
                         return a.order < b.order;
                     });
    const std::string key = meta.type_name;
    components_[key] = std::move(meta);
}

const ComponentMeta* MetaRegistry::find(std::string_view type_name) const {
    const auto it = components_.find(std::string(type_name));
    return it == components_.end() ? nullptr : &it->second;
}

std::vector<const ComponentMeta*> MetaRegistry::all() const {
    std::vector<const ComponentMeta*> result;
    result.reserve(components_.size());
    for (const auto& kv : components_) result.push_back(&kv.second);
    return result;
}

} // namespace gal::ir
