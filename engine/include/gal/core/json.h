#pragma once

#include <string>
#include <utility>
#include <vector>

namespace gal::core {

// 极简 JSON 值。核心层刻意不引入第三方依赖，因此自带一个只够用的解析器。
struct Json {
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string text;
    std::vector<Json> items;                           // Array
    std::vector<std::pair<std::string, Json>> members; // Object

    const Json* find(const std::string& key) const;
    bool is_null() const { return type == Type::Null; }
    bool as_bool(bool fallback = false) const;
    double as_number(double fallback = 0.0) const;
    std::string as_string(const std::string& fallback = {}) const;

    // 构造辅助（用于序列化）
    static Json object();
    static Json array();
    static Json string(std::string v);
    static Json from_number(double v);
    static Json from_bool(bool v);
    void push(Json v);
    void set(const std::string& key, Json v);
};

class JsonParser {
public:
    // 解析失败时返回 false，并通过 error 给出带偏移量的原因
    static bool parse(const std::string& text, Json* out, std::string* error);
};

// 序列化为带缩进的 UTF-8 文本（工程态 JSON 需可 Git diff、可人工阅读）
std::string json_dump(const Json& value, int indent = 0);

} // namespace gal::core
