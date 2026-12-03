#include "gal/editor/ui/expression.h"

#include "gal/util/string_util.h"

#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace gal::editor::ui {

namespace {

using gal::util::parse_number;
using gal::util::unquote;

// ---------------------------------------------------------------------------
// 词法分析：把表达式切成 token 流。
// ---------------------------------------------------------------------------

enum class TokType { Number, String, Ident, Op, LParen, RParen, Comma, End };

struct Token {
    TokType type = TokType::End;
    std::string text;   // Ident / Op / String（String 已去引号）
    double number = 0.0;
    std::size_t pos = 0; // 在原始表达式中的起始位置（诊断用）
};

bool is_ident_start(char c) {
    return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}
bool is_ident_char(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

// 从 position 起切一个 token。失败返回 false（填 error）。
bool next_token(std::string_view expr, std::size_t& position, Token& out, ExpressionError* error) {
    while (position < expr.size() && std::isspace(static_cast<unsigned char>(expr[position])) != 0) {
        ++position;
    }
    if (position >= expr.size()) {
        out = Token{TokType::End, "", 0.0, position};
        return true;
    }

    const std::size_t start = position;
    const char c = expr[position];

    // 数字字面量（支持小数）
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
        std::size_t end = position;
        while (end < expr.size() &&
               (std::isdigit(static_cast<unsigned char>(expr[end])) != 0 || expr[end] == '.')) {
            ++end;
        }
        const std::string text(expr.substr(start, end - start));
        double value = 0.0;
        if (!parse_number(text, &value)) {
            if (error != nullptr) *error = {start, "非法数字字面量: " + text};
            return false;
        }
        position = end;
        out = Token{TokType::Number, text, value, start};
        return true;
    }

    // 字符串字面量（双引号或单引号）
    if (c == '"' || c == '\'') {
        const char quote = c;
        std::size_t end = position + 1;
        while (end < expr.size() && expr[end] != quote) {
            ++end;
        }
        if (end >= expr.size()) {
            if (error != nullptr) *error = {start, "字符串缺少结束引号"};
            return false;
        }
        const std::string raw(expr.substr(start + 1, end - start - 1));
        position = end + 1;
        out = Token{TokType::String, raw, 0.0, start};
        return true;
    }

    // 标识符（变量名 / true / false / 内置函数名）
    if (is_ident_start(c)) {
        std::size_t end = position;
        while (end < expr.size() && is_ident_char(expr[end])) {
            ++end;
        }
        position = end;
        out = Token{TokType::Ident, std::string(expr.substr(start, end - start)), 0.0, start};
        return true;
    }

    // 双字符运算符优先
    if (position + 1 < expr.size()) {
        const std::string two(expr.substr(position, 2));
        if (two == "==" || two == "!=" || two == ">=" || two == "<=" || two == "&&" || two == "||") {
            position += 2;
            out = Token{TokType::Op, two, 0.0, start};
            return true;
        }
    }

    // 单字符
    if (c == '(') { ++position; out = Token{TokType::LParen, "(", 0.0, start}; return true; }
    if (c == ')') { ++position; out = Token{TokType::RParen, ")", 0.0, start}; return true; }
    if (c == ',') { ++position; out = Token{TokType::Comma, ",", 0.0, start}; return true; }
    if (c == '+' || c == '-' || c == '*' || c == '/' || c == '%' || c == '>' || c == '<' || c == '!') {
        ++position;
        out = Token{TokType::Op, std::string(1, c), 0.0, start};
        return true;
    }

    if (error != nullptr) *error = {start, std::string("无法识别的字符: ") + c};
    return false;
}

bool tokenize(std::string_view expr, std::vector<Token>& tokens, ExpressionError* error) {
    std::size_t pos = 0;
    for (;;) {
        Token tok;
        if (!next_token(expr, pos, tok, error)) return false;
        const bool end = (tok.type == TokType::End);
        tokens.push_back(std::move(tok));
        if (end) return true;
    }
}

// ---------------------------------------------------------------------------
// 递归下降解析器（含优先级）。
// ---------------------------------------------------------------------------

// 表达式递归解析的最大深度。表达式来自工程 JSON（不可信输入），超限即报错
// 而非 recurse to crash（栈溢出）。正常手写条件远达不到这个深度。
constexpr int kMaxParseDepth = 100;

// 二元运算符优先级，数值越大绑定越紧：|| < && < 比较 < 加减 < 乘除取模。
int binary_precedence(const std::string& op) {
    if (op == "||") return 1;
    if (op == "&&") return 2;
    if (op == "==" || op == "!=" || op == ">" || op == ">=" || op == "<" || op == "<=") return 3;
    if (op == "+" || op == "-") return 4;
    if (op == "*" || op == "/" || op == "%") return 5;
    return -1; // 非二元运算符
}

struct Node {
    enum class Kind { Number, Bool, String, Variable, Unary, Binary, Call };
    Kind kind = Kind::Number;
    std::string op;                 // Unary/Binary：运算符
    double number = 0.0;            // Number
    bool bool_value = false;        // Bool
    std::string text;               // String / Variable / Call：文本（Call 为函数名）
    std::vector<Node> args;         // Call：实参
    std::vector<Node> children;     // Unary[0] / Binary[0]=左 [1]=右
};

class Parser {
public:
    explicit Parser(std::vector<Token> tokens, ExpressionError* error)
        : tokens_(std::move(tokens)), error_(error) {}

    bool parse(Node* out) {
        if (!parse_expression(0, out)) return false;
        if (peek().type != TokType::End) {
            return fail(peek().pos, "表达式末尾有多余内容: " + peek().text);
        }
        return true;
    }

private:
    const Token& peek() const { return tokens_[index_]; }
    const Token& advance() { return tokens_[index_++]; }

    bool fail(std::size_t pos, const std::string& message) {
        if (error_ != nullptr && error_->message.empty()) {
            *error_ = {pos, message};
        }
        return false;
    }

    bool parse_expression(int min_precedence, Node* out) {
        // 深度守卫：表达式来自工程 JSON（不可信输入），无限深嵌套（!!!!... /
        // ((((...）会栈溢出打崩程序。超过上限即报错，而非 recurse to crash。
        if (depth_ >= kMaxParseDepth) {
            return fail(peek().pos, "表达式嵌套过深");
        }
        ++depth_;
        struct DepthGuard {
            int& d;
            ~DepthGuard() { --d; }
        } guard{depth_};

        if (!parse_unary(out)) return false;
        for (;;) {
            const Token& tok = peek();
            if (tok.type != TokType::Op) break;
            const int prec = binary_precedence(tok.text);
            if (prec < 0 || prec < min_precedence) break;

            const std::string op = advance().text;
            Node right;
            if (!parse_expression(prec + 1, &right)) return false; // 左结合
            Node node;
            node.kind = Node::Kind::Binary;
            node.op = op;
            node.children.push_back(std::move(*out));
            node.children.push_back(std::move(right));
            *out = std::move(node);
        }
        return true;
    }

    bool parse_unary(Node* out) {
        if (depth_ >= kMaxParseDepth) {
            return fail(peek().pos, "表达式嵌套过深");
        }
        ++depth_;
        struct DepthGuard {
            int& d;
            ~DepthGuard() { --d; }
        } guard{depth_};

        const Token& tok = peek();
        if (tok.type == TokType::Op && (tok.text == "-" || tok.text == "!")) {
            advance();
            Node operand;
            if (!parse_unary(&operand)) return false;
            out->kind = Node::Kind::Unary;
            out->op = tok.text;
            out->children.push_back(std::move(operand));
            return true;
        }
        return parse_primary(out);
    }

    bool parse_primary(Node* out) {
        const Token tok = peek();

        if (tok.type == TokType::Number) {
            advance();
            out->kind = Node::Kind::Number;
            out->number = tok.number;
            return true;
        }
        if (tok.type == TokType::String) {
            advance();
            out->kind = Node::Kind::String;
            out->text = tok.text;
            return true;
        }
        if (tok.type == TokType::Ident) {
            advance();
            if (tok.text == "true" || tok.text == "false") {
                out->kind = Node::Kind::Bool;
                out->bool_value = (tok.text == "true");
                return true;
            }
            if (peek().type == TokType::LParen) {
                return parse_call(tok.text, out);
            }
            out->kind = Node::Kind::Variable;
            out->text = tok.text;
            return true;
        }
        if (tok.type == TokType::LParen) {
            advance();
            if (!parse_expression(0, out)) return false;
            if (peek().type != TokType::RParen) {
                return fail(peek().pos, "缺少右括号 )");
            }
            advance();
            return true;
        }

        return fail(tok.pos, "意外的符号: " + tok.text);
    }

    bool parse_call(const std::string& name, Node* out) {
        advance(); // 吃掉 (
        out->kind = Node::Kind::Call;
        out->text = name;
        if (peek().type == TokType::RParen) {
            advance();
            return true; // 无参
        }
        for (;;) {
            Node arg;
            if (!parse_expression(0, &arg)) return false;
            out->args.push_back(std::move(arg));
            if (peek().type == TokType::Comma) {
                advance();
                continue;
            }
            break;
        }
        if (peek().type != TokType::RParen) {
            return fail(peek().pos, "函数调用缺少右括号 )");
        }
        advance();
        return true;
    }

    std::vector<Token> tokens_;
    std::size_t index_ = 0;
    ExpressionError* error_;
    int depth_ = 0; // 递归深度（parse_expression/parse_unary 共用），防恶意深嵌套栈溢出
};

// ---------------------------------------------------------------------------
// 求值
// ---------------------------------------------------------------------------

std::string value_to_string(const ExpressionValue& v) {
    if (const bool* b = std::get_if<bool>(&v)) return *b ? "true" : "false";
    if (const double* d = std::get_if<double>(&v)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%g", *d);
        return buf;
    }
    if (const std::string* s = std::get_if<std::string>(&v)) return *s;
    return "null";
}

// 把值当布尔（用于 !、&&、||、真值判断）。null / string 视为 false。
bool value_as_bool(const ExpressionValue& v) {
    if (const bool* b = std::get_if<bool>(&v)) return *b;
    if (const double* d = std::get_if<double>(&v)) return *d != 0.0;
    return false;
}

// 按比较符把 cmp（-1/0/1）转成布尔结果。
bool compare_with(const std::string& op, int cmp) {
    if (op == ">") return cmp > 0;
    if (op == ">=") return cmp >= 0;
    if (op == "<") return cmp < 0;
    if (op == "<=") return cmp <= 0;
    return false;
}

ExpressionValue eval_numeric_binary(const std::string& op, double lhs, double rhs) {
    if (op == "+") return lhs + rhs;
    if (op == "-") return lhs - rhs;
    if (op == "*") return lhs * rhs;
    if (op == "/") {
        if (rhs == 0.0) return ExpressionValue{std::monostate{}};
        return lhs / rhs;
    }
    if (op == "%") {
        if (rhs == 0.0) return ExpressionValue{std::monostate{}};
        return std::fmod(lhs, rhs);
    }
    return ExpressionValue{std::monostate{}};
}

ExpressionValue eval_node(const Node& node, const ExpressionScope& scope, ExpressionError* error) {
    switch (node.kind) {
    case Node::Kind::Number:
        return node.number;
    case Node::Kind::Bool:
        return node.bool_value;
    case Node::Kind::String:
        return node.text;
    case Node::Kind::Variable: {
        const ExpressionValue* v = scope.get(node.text);
        return v != nullptr ? *v : ExpressionValue{std::monostate{}};
    }
    case Node::Kind::Unary: {
        const ExpressionValue operand = eval_node(node.children[0], scope, error);
        if (node.op == "!") return !value_as_bool(operand);
        if (node.op == "-") {
            if (const double* d = std::get_if<double>(&operand)) return -*d;
            if (error != nullptr && error->message.empty()) {
                *error = {0, "一元负号只能作用于数字"};
            }
            return ExpressionValue{std::monostate{}};
        }
        return ExpressionValue{std::monostate{}};
    }
    case Node::Kind::Binary: {
        const std::string& op = node.op;

        // 短路求值：&& ||
        if (op == "&&" || op == "||") {
            const bool lb = value_as_bool(eval_node(node.children[0], scope, error));
            if (op == "&&" && !lb) return false;
            if (op == "||" && lb) return true;
            return value_as_bool(eval_node(node.children[1], scope, error));
        }

        const ExpressionValue lhs = eval_node(node.children[0], scope, error);
        const ExpressionValue rhs = eval_node(node.children[1], scope, error);

        // 算术（+ 对字符串做拼接）
        if (op == "+" || op == "-" || op == "*" || op == "/" || op == "%") {
            if (op == "+" &&
                (std::holds_alternative<std::string>(lhs) || std::holds_alternative<std::string>(rhs))) {
                return value_to_string(lhs) + value_to_string(rhs);
            }
            const double* ld = std::get_if<double>(&lhs);
            const double* rd = std::get_if<double>(&rhs);
            if (ld != nullptr && rd != nullptr) return eval_numeric_binary(op, *ld, *rd);
            if (error != nullptr && error->message.empty()) {
                *error = {0, "算术运算需要数字操作数: " + op};
            }
            return ExpressionValue{std::monostate{}};
        }

        // 相等 / 不等：同类型比，数字与字符串跨类型按字符串比
        if (op == "==" || op == "!=") {
            bool equal = false;
            const bool* lb = std::get_if<bool>(&lhs);
            const bool* rb = std::get_if<bool>(&rhs);
            const double* ld = std::get_if<double>(&lhs);
            const double* rd = std::get_if<double>(&rhs);
            const std::string* ls = std::get_if<std::string>(&lhs);
            const std::string* rs = std::get_if<std::string>(&rhs);
            if (lb != nullptr && rb != nullptr) equal = *lb == *rb;
            else if (ld != nullptr && rd != nullptr) equal = *ld == *rd;
            else if (ls != nullptr && rs != nullptr) equal = *ls == *rs;
            else if (ld != nullptr && rs != nullptr) equal = value_to_string(lhs) == *rs;
            else if (ls != nullptr && rd != nullptr) equal = *ls == value_to_string(rhs);
            else if (lb != nullptr && rd != nullptr) equal = (*lb ? 1.0 : 0.0) == *rd;
            else if (ld != nullptr && rb != nullptr) equal = *ld == (*rb ? 1.0 : 0.0);
            return op == "==" ? equal : !equal;
        }

        // 大小比较：数字按数值，否则按字符串
        if (op == ">" || op == ">=" || op == "<" || op == "<=") {
            const double* ld = std::get_if<double>(&lhs);
            const double* rd = std::get_if<double>(&rhs);
            int cmp = 0;
            if (ld != nullptr && rd != nullptr) {
                cmp = (*ld > *rd) - (*ld < *rd);
            } else {
                const std::string ls = value_to_string(lhs);
                const std::string rs = value_to_string(rhs);
                const int raw = ls.compare(rs);
                cmp = (raw > 0) - (raw < 0);
            }
            return compare_with(op, cmp);
        }

        return ExpressionValue{std::monostate{}};
    }
    case Node::Kind::Call: {
        // 内置函数：min / max / abs
        std::vector<double> nums;
        for (const Node& a : node.args) {
            const ExpressionValue r = eval_node(a, scope, error);
            if (const double* d = std::get_if<double>(&r)) nums.push_back(*d);
            else if (const bool* b = std::get_if<bool>(&r)) nums.push_back(*b ? 1.0 : 0.0);
        }
        if (node.text == "min" && !nums.empty()) {
            double m = nums[0];
            for (double n : nums) m = std::min(m, n);
            return m;
        }
        if (node.text == "max" && !nums.empty()) {
            double m = nums[0];
            for (double n : nums) m = std::max(m, n);
            return m;
        }
        if (node.text == "abs" && nums.size() == 1) return std::fabs(nums[0]);
        if (error != nullptr && error->message.empty()) {
            *error = {0, "未知函数: " + node.text};
        }
        return ExpressionValue{std::monostate{}};
    }
    }
    return ExpressionValue{std::monostate{}};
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

bool SimpleEvaluator::evaluate_value(std::string_view expression, const ExpressionScope& scope,
                                     ExpressionValue* value, ExpressionError* error) const {
    if (value == nullptr) return false;
    ExpressionError local_error;
    ExpressionError* err = (error != nullptr) ? error : &local_error;
    *err = ExpressionError{};

    std::vector<Token> tokens;
    if (!tokenize(expression, tokens, err)) {
        *value = ExpressionValue{std::monostate{}};
        return false;
    }
    Parser parser(std::move(tokens), err);
    Node ast;
    if (!parser.parse(&ast)) {
        *value = ExpressionValue{std::monostate{}};
        return false;
    }
    *value = eval_node(ast, scope, err);
    // 类型错误（如字符串做算术）也会填 err，视为失败。
    if (!err->message.empty()) return false;
    return true;
}

bool SimpleEvaluator::evaluate(std::string_view expression, const ExpressionScope& scope, bool* out) const {
    if (out == nullptr) return false;
    ExpressionValue value;
    ExpressionError error;
    const bool ok = evaluate_value(expression, scope, &value, &error);
    if (!ok) {
        *out = true; // 求值失败：保守取真，与旧口径一致
        return false;
    }
    *out = value_as_bool(value);
    return true;
}

} // namespace gal::editor::ui
