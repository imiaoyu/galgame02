#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <variant>

namespace gal::editor::ui {

using ExpressionValue = std::variant<std::monostate, double, bool, std::string>;

// 表达式求值作用域：字段名 -> 标量值
class ExpressionScope {
public:
    void set_number(const std::string& key, double value);
    void set_bool(const std::string& key, bool value);
    void set_string(const std::string& key, std::string value);

    const ExpressionValue* get(const std::string& key) const;
    std::size_t size() const { return values_.size(); }

private:
    std::map<std::string, ExpressionValue> values_;
};

// 求值器接口。共享表达式解释器（引擎侧）实现该接口后注入，
// 编辑器侧只依赖接口，不依赖具体解释器。
class ExpressionEvaluator {
public:
    virtual ~ExpressionEvaluator() = default;

    // 返回 true 表示成功求值。失败时 out 保持保守值（true），
    // 保证字段不会因为表达式无法求值而"凭空消失"。
    virtual bool evaluate(std::string_view expression, const ExpressionScope& scope, bool* out) const = 0;
};

// 轻量求值器：支持 true / false、裸标识符真值判断，以及 ident == / != literal 比较。
// TODO(A-03): 当前只支持比较与真值判断；算术、布尔、括号、内置函数与类型诊断待补。
// 补齐时替换本实现的 evaluate()，接口不变，调用方无需改动。
class SimpleEvaluator : public ExpressionEvaluator {
public:
    bool evaluate(std::string_view expression, const ExpressionScope& scope, bool* out) const override;
};

} // namespace gal::editor::ui
