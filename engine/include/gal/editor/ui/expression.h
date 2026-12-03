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

// 解析/求值诊断：出错位置 + 消息。供校验面板定位「看起来对但不生效」的条件。
struct ExpressionError {
    std::size_t position = 0;
    std::string message;
};

// 完整求值器（A-03）：算术（+ - * / %）、布尔（&& || !）、比较（== != > >= < <=）、
// 括号、优先级、数字/字符串/布尔字面量、标识符变量、内置函数（min/max/abs）、类型诊断。
// 取代旧的两套实现（本文件旧 SimpleEvaluator 的 ==/!=，以及 story_runner 里内联的
// >=/<=/>/<）——现在是唯一一套、且能力完整。
class SimpleEvaluator : public ExpressionEvaluator {
public:
    bool evaluate(std::string_view expression, const ExpressionScope& scope, bool* out) const override;

    // 带诊断的求值：失败时填 error（位置 + 消息），成功时 value 为结果。
    bool evaluate_value(std::string_view expression, const ExpressionScope& scope,
                        ExpressionValue* value, ExpressionError* error) const;
};

} // namespace gal::editor::ui
