#include "gal/core/json.h"

#include <cctype>
#include <charconv>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <sstream>

namespace gal::core {

const Json* Json::find(const std::string& key) const {
    if (type != Type::Object) return nullptr;
    for (const auto& kv : members) {
        if (kv.first == key) return &kv.second;
    }
    return nullptr;
}

bool Json::as_bool(bool fallback) const {
    if (type == Type::Bool) return boolean;
    if (type == Type::Number) return number != 0.0;
    return fallback;
}

double Json::as_number(double fallback) const {
    if (type == Type::Number) return number;
    if (type == Type::Bool) return boolean ? 1.0 : 0.0;
    return fallback;
}

std::string Json::as_string(const std::string& fallback) const {
    if (type == Type::String) return text;
    if (type == Type::Number) {
        std::ostringstream os;
        os << number;
        return os.str();
    }
    return fallback;
}

namespace {

struct Parser {
    const std::string& src;
    std::size_t pos = 0;
    std::string error;

    explicit Parser(const std::string& s) : src(s) {}

    bool fail(const std::string& msg) {
        if (error.empty()) {
            std::ostringstream os;
            os << msg << "（偏移 " << pos << "）";
            error = os.str();
        }
        return false;
    }

    void skip_ws() {
        while (pos < src.size()) {
            const char c = src[pos];
            if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
                ++pos;
            } else {
                break;
            }
        }
    }

    bool literal(const char* word, Json::Type t, Json* out, bool boolean_value) {
        const std::size_t len = std::char_traits<char>::length(word);
        if (src.compare(pos, len, word) != 0) return fail("无法识别的字面量");
        pos += len;
        out->type = t;
        out->boolean = boolean_value;
        return true;
    }

    static void append_utf8(std::string& target, unsigned int code) {
        if (code < 0x80) {
            target.push_back(static_cast<char>(code));
        } else if (code < 0x800) {
            target.push_back(static_cast<char>(0xC0 | (code >> 6)));
            target.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else if (code < 0x10000) {
            target.push_back(static_cast<char>(0xE0 | (code >> 12)));
            target.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            target.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        } else {
            // 码点 >= 0x10000（如 emoji）需要 4 字节，原先落入 3 字节分支会截断成非法序列。
            target.push_back(static_cast<char>(0xF0 | (code >> 18)));
            target.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
            target.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
            target.push_back(static_cast<char>(0x80 | (code & 0x3F)));
        }
    }

    bool hex4(unsigned int* out) {
        if (pos + 4 > src.size()) return fail("\\u 转义不完整");
        unsigned int value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = src[pos + static_cast<std::size_t>(i)];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= static_cast<unsigned int>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value |= static_cast<unsigned int>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                value |= static_cast<unsigned int>(c - 'A' + 10);
            } else {
                return fail("\\u 转义包含非法字符");
            }
        }
        pos += 4;
        *out = value;
        return true;
    }

    bool parse_string(std::string* out) {
        if (pos >= src.size() || src[pos] != '"') return fail("期望字符串");
        ++pos;
        out->clear();
        while (pos < src.size()) {
            const char c = src[pos++];
            if (c == '"') return true;
            if (c != '\\') {
                out->push_back(c);
                continue;
            }
            if (pos >= src.size()) return fail("转义序列不完整");
            const char esc = src[pos++];
            switch (esc) {
                case '"': out->push_back('"'); break;
                case '\\': out->push_back('\\'); break;
                case '/': out->push_back('/'); break;
                case 'b': out->push_back('\b'); break;
                case 'f': out->push_back('\f'); break;
                case 'n': out->push_back('\n'); break;
                case 'r': out->push_back('\r'); break;
                case 't': out->push_back('\t'); break;
                case 'u': {
                    unsigned int code = 0;
                    if (!hex4(&code)) return false;
                    // 非法代理统一替换为 U+FFFD（不报错），保证解析结果始终是可输出的有效 UTF-8。
                    constexpr unsigned int kReplacement = 0xFFFD;
                    if (code >= 0xD800 && code <= 0xDBFF) {
                        // 高代理：必须紧跟一个 [0xDC00,0xDFFF] 的低代理才能合成码点。
                        if (pos + 1 < src.size() && src[pos] == '\\' && src[pos + 1] == 'u') {
                            pos += 2;
                            unsigned int low = 0;
                            if (!hex4(&low)) return false;
                            if (low >= 0xDC00 && low <= 0xDFFF) {
                                // 先校验 low 再相减，否则 low - 0xDC00 会下溢成巨大码点。
                                const unsigned int cp =
                                    0x10000u + ((code - 0xD800u) << 10) + (low - 0xDC00u);
                                append_utf8(*out, cp);
                            } else {
                                // 后续 \u 不是低代理：高代理替换为 U+FFFD，第二个码点照常处理。
                                append_utf8(*out, kReplacement);
                                append_utf8(*out, (low >= 0xD800 && low <= 0xDFFF) ? kReplacement : low);
                            }
                        } else {
                            // 孤立高代理：替换为 U+FFFD。
                            append_utf8(*out, kReplacement);
                        }
                    } else if (code >= 0xDC00 && code <= 0xDFFF) {
                        // 孤立低代理：替换为 U+FFFD，杜绝 low - 0xDC00 下溢。
                        append_utf8(*out, kReplacement);
                    } else {
                        append_utf8(*out, code);
                    }
                    break;
                }
                default: return fail("未知转义字符");
            }
        }
        return fail("字符串未闭合");
    }

    bool parse_number(Json* out) {
        const char* begin = src.c_str() + pos;
        char* end = nullptr;
        const double value = std::strtod(begin, &end);
        if (end == begin) return fail("无法解析数字");
        pos += static_cast<std::size_t>(end - begin);
        out->type = Json::Type::Number;
        out->number = value;
        return true;
    }

    bool parse_array(Json* out) {
        ++pos; // '['
        out->type = Json::Type::Array;
        skip_ws();
        if (pos < src.size() && src[pos] == ']') {
            ++pos;
            return true;
        }
        while (true) {
            Json item;
            if (!parse_value(&item)) return false;
            out->items.push_back(std::move(item));
            skip_ws();
            if (pos >= src.size()) return fail("数组未闭合");
            if (src[pos] == ',') {
                ++pos;
                continue;
            }
            if (src[pos] == ']') {
                ++pos;
                return true;
            }
            return fail("数组中期望 ',' 或 ']'");
        }
    }

    bool parse_object(Json* out) {
        ++pos; // '{'
        out->type = Json::Type::Object;
        skip_ws();
        if (pos < src.size() && src[pos] == '}') {
            ++pos;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(&key)) return false;
            skip_ws();
            if (pos >= src.size() || src[pos] != ':') return fail("对象中期望 ':'");
            ++pos;
            Json value;
            if (!parse_value(&value)) return false;
            out->members.emplace_back(std::move(key), std::move(value));
            skip_ws();
            if (pos >= src.size()) return fail("对象未闭合");
            if (src[pos] == ',') {
                ++pos;
                continue;
            }
            if (src[pos] == '}') {
                ++pos;
                return true;
            }
            return fail("对象中期望 ',' 或 '}'");
        }
    }

    bool parse_value(Json* out) {
        skip_ws();
        if (pos >= src.size()) return fail("内容意外结束");
        const char c = src[pos];
        if (c == '{') return parse_object(out);
        if (c == '[') return parse_array(out);
        if (c == '"') {
            out->type = Json::Type::String;
            return parse_string(&out->text);
        }
        if (c == 't') return literal("true", Json::Type::Bool, out, true);
        if (c == 'f') return literal("false", Json::Type::Bool, out, false);
        if (c == 'n') return literal("null", Json::Type::Null, out, false);
        return parse_number(out);
    }
};

} // namespace

bool JsonParser::parse(const std::string& text, Json* out, std::string* error) {
    if (out == nullptr) return false;
    Parser parser(text);
    if (!parser.parse_value(out)) {
        if (error != nullptr) *error = parser.error;
        return false;
    }
    parser.skip_ws();
    if (parser.pos != text.size()) {
        if (error != nullptr) {
            std::ostringstream os;
            os << "解析结束后仍有剩余内容（偏移 " << parser.pos << "）";
            *error = os.str();
        }
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// 构造辅助与序列化
// ---------------------------------------------------------------------------
Json Json::object() { Json j; j.type = Type::Object; return j; }
Json Json::array() { Json j; j.type = Type::Array; return j; }
Json Json::string(std::string v) { Json j; j.type = Type::String; j.text = std::move(v); return j; }
Json Json::from_number(double v) { Json j; j.type = Type::Number; j.number = v; return j; }
Json Json::from_bool(bool v) { Json j; j.type = Type::Bool; j.boolean = v; return j; }
void Json::push(Json v) { items.push_back(std::move(v)); }
void Json::set(const std::string& key, Json v) { members.emplace_back(key, std::move(v)); }

namespace {

std::string escape_json(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    static const char* hex = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[(c >> 4) & 0xF];
                    out += hex[c & 0xF];
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

std::string pad(int n) { return std::string(static_cast<std::size_t>(n) * 2, ' '); }

} // namespace

std::string json_dump(const Json& value, int indent) {
    switch (value.type) {
        case Json::Type::Null: return "null";
        case Json::Type::Bool: return value.boolean ? "true" : "false";
        case Json::Type::Number: {
            // 用 to_chars 的「最短往返」表示：既保证解析回来数值完全一致，
            // 又不会把 0.082 写成 0.082000000000000003（工程文件要能读、能 diff）。
            char buffer[64] = {};
            const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value.number);
            if (result.ec == std::errc()) return std::string(buffer, result.ptr);
            // 理论上到不了这里；保留旧的 17 位兜底，避免极端值静默变 0。
            std::ostringstream os;
            os << std::setprecision(std::numeric_limits<double>::max_digits10) << value.number;
            return os.str();
        }
        case Json::Type::String: return "\"" + escape_json(value.text) + "\"";
        case Json::Type::Array: {
            if (value.items.empty()) return "[]";
            std::string out = "[\n";
            for (std::size_t i = 0; i < value.items.size(); ++i) {
                out += pad(indent + 1) + json_dump(value.items[i], indent + 1);
                out += (i + 1 == value.items.size()) ? "\n" : ",\n";
            }
            out += pad(indent) + "]";
            return out;
        }
        case Json::Type::Object: {
            if (value.members.empty()) return "{}";
            std::string out = "{\n";
            for (std::size_t i = 0; i < value.members.size(); ++i) {
                out += pad(indent + 1) + "\"" + escape_json(value.members[i].first) + "\": ";
                out += json_dump(value.members[i].second, indent + 1);
                out += (i + 1 == value.members.size()) ? "\n" : ",\n";
            }
            out += pad(indent) + "}";
            return out;
        }
    }
    return "null";
}

} // namespace gal::core
