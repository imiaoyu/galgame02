#include "gal/editor/ui/expression.h"

#include "gal/util/string_util.h"

#include <cctype>

namespace gal::editor::ui {

// trim / parse_number / unquote 统一使用公共实现，消除本文件的重复造轮子。
using gal::util::parse_number;
using gal::util::trim;
using gal::util::unquote;

namespace {

bool is_identifier(const std::string& text) {
    if (text.empty()) return false;
    if (!std::isalpha(static_cast<unsigned char>(text[0])) && text[0] != '_') return false;
    for (char c : text) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    }
    return true;
}

bool literal_equals(const ExpressionValue& lhs, const std::string& literal) {
    if (const bool* b = std::get_if<bool>(&lhs)) {
        if (literal == "true") return *b;
        if (literal == "false") return !*b;
        return false;
    }
    if (const double* d = std::get_if<double>(&lhs)) {
        if (literal == "true") return *d != 0.0;
        if (literal == "false") return *d == 0.0;
        double rhs = 0.0;
        if (parse_number(literal, &rhs)) return *d == rhs;
        return false;
    }
    if (const std::string* s = std::get_if<std::string>(&lhs)) {
        return *s == unquote(literal);
    }
    return literal == "null";
}

} // namespace

void ExpressionScope::set_number(const std::string& key, double value) {
    values_[key] = value;
}

void ExpressionScope::set_bool(const std::string& key, bool value) {
    values_[key] = value;
}

void ExpressionScope::set_string(const std::string& key, std::string value) {
    values_[key] = std::move(value);
}

const ExpressionValue* ExpressionScope::get(const std::string& key) const {
    const auto it = values_.find(key);
    return it == values_.end() ? nullptr : &it->second;
}

bool SimpleEvaluator::evaluate(std::string_view expression, const ExpressionScope& scope, bool* out) const {
    const std::string text = trim(expression);
    if (out == nullptr) return false;
    if (text.empty() || text == "true") {
        *out = true;
        return true;
    }
    if (text == "false") {
        *out = false;
        return true;
    }

    // 优先解析比较表达式
    std::size_t op_pos = text.find("==");
    std::size_t op_len = 2;
    const std::size_t ne_pos = text.find("!=");
    if (op_pos == std::string::npos || (ne_pos != std::string::npos && ne_pos < op_pos)) {
        op_pos = ne_pos;
        op_len = 2;
    }

    if (op_pos != std::string::npos) {
        const std::string left = trim(std::string_view(text).substr(0, op_pos));
        const std::string right = trim(std::string_view(text).substr(op_pos + op_len));
        if (!is_identifier(left)) {
            *out = true;
            return false;
        }
        const ExpressionValue* value = scope.get(left);
        if (value == nullptr) {
            *out = true;
            return false;
        }
        const bool equal = literal_equals(*value, right);
        *out = (op_len == 2 && text.compare(op_pos, 2, "==") == 0) ? equal : !equal;
        return true;
    }

    // 裸标识符：按真值判断
    if (is_identifier(text)) {
        const ExpressionValue* value = scope.get(text);
        if (value == nullptr) {
            *out = true;
            return false;
        }
        if (const bool* b = std::get_if<bool>(value)) {
            *out = *b;
        } else if (const double* d = std::get_if<double>(value)) {
            *out = *d != 0.0;
        } else if (const std::string* s = std::get_if<std::string>(value)) {
            *out = !s->empty();
        } else {
            *out = true;
        }
        return true;
    }

    *out = true;
    return false;
}

} // namespace gal::editor::ui
