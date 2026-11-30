#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <variant>
#include <vector>

namespace gal::ir {

struct Vec2 {
    float x = 0.f;
    float y = 0.f;
};

struct Vec3 {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
};

struct Vec4 {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float w = 0.f;
};

struct Color {
    float r = 0.f;
    float g = 0.f;
    float b = 0.f;
    float a = 1.f;
};

// 标量联合：用于字段默认值等轻量场景
using Scalar = std::variant<std::monostate, bool, int64_t, double, std::string>;

enum class ValueType {
    Null,
    Bool,
    Int,
    Float,
    String,
    Vec2,
    Vec3,
    Vec4,
    Color,
    Array,
    Map,
    StructRef,
};

class Value;
using ValuePtr = std::shared_ptr<Value>;

// IR 运行时值。刻意做成"胖值"而非 variant 套 variant，便于 Inspector 读写与嵌套访问。
class Value {
public:
    Value() = default;
    explicit Value(bool v);
    explicit Value(int64_t v);
    explicit Value(double v);
    explicit Value(std::string v);
    explicit Value(const char* v);

    static Value make_array();
    static Value make_map();
    static Value make_struct();

    ValueType type() const { return type_; }
    bool is_null() const { return type_ == ValueType::Null; }

    bool as_bool(bool fallback = false) const;
    int64_t as_int(int64_t fallback = 0) const;
    double as_float(double fallback = 0.0) const;
    std::string as_string(const std::string& fallback = {}) const;
    Vec4 as_vec4() const { return vec_; }

    // 容器访问：数组 / 映射 / 结构体
    std::size_t size() const;
    const ValuePtr& at(std::size_t index) const;
    ValuePtr at(std::size_t index); // 越界时自动扩容并补空值
    const ValuePtr* find(const std::string& key) const;
    ValuePtr member(const std::string& key); // 不存在则创建
    void set_member(const std::string& key, Value value);
    void push_back(Value value);

    bool operator==(const Value& other) const;
    bool operator!=(const Value& other) const { return !(*this == other); }

private:
    ValueType type_ = ValueType::Null;
    Scalar scalar_;
    Vec4 vec_{};
    std::vector<ValuePtr> items_;
    std::map<std::string, ValuePtr> members_;
};

} // namespace gal::ir
