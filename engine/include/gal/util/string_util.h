#pragma once

// ---------------------------------------------------------------------------
// 通用字符串工具（header-only，无第三方依赖）。
// 汇集此前散落在 expression.cpp / story_runner.cpp / resource_manager.cpp /
// audio_bus.cpp 中的重复实现，全工程统一从这里取用。
// ---------------------------------------------------------------------------

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace gal::util {

// 去掉首尾空白。参数用 string_view，std::string / 字面量 / substr 结果都能直接传入。
inline std::string trim(std::string_view text) {
    std::size_t begin = 0;
    std::size_t end = text.size();
    while (begin < end && std::isspace(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return std::string(text.substr(begin, end - begin));
}

// 严格解析整个字符串为数字（ strtod 要求消费到结尾），成功写入 *out 并返回 true。
// 与原有实现一致：空串、部分解析、尾随字符都视为失败。
inline bool parse_number(const std::string& text, double* out) {
    if (text.empty()) return false;
    const char* begin = text.c_str();
    char* end = nullptr;
    const double value = std::strtod(begin, &end);
    if (end == begin || *end != '\0') return false;
    *out = value;
    return true;
}

// 先 trim，再去掉两端配对引号（"..." 或 '...'）；不配对则原样返回 trim 后的结果。
inline std::string unquote(std::string text) {
    text = trim(text);
    if (text.size() >= 2) {
        const char front = text.front();
        const char back = text.back();
        if ((front == '"' && back == '"') || (front == '\'' && back == '\'')) {
            return text.substr(1, text.size() - 2);
        }
    }
    return text;
}

// 文件是否可读：空路径直接否。
// 注意：不能用 std::ifstream(path) 直接传窄字符串——Windows 下它按 ACP（GBK）解析，
// 中文目录（如 assets/Character/女主1/）会误判为不可读，进而让音频/资源检测静默失败。
// 必须经 std::filesystem::u8path 转成宽字符路径。
inline bool is_readable_file(const std::string& path) {
    if (path.empty()) return false;
    std::error_code ec;
    const auto wide = std::filesystem::u8path(path);
    if (!std::filesystem::exists(wide, ec) || ec) return false;
    std::ifstream file(wide, std::ios::binary);
    return file.good();
}

// 按 UTF-8 码点边界截断到最多 max_chars 个字符，绝不切在续字节中间。
// 孤立续字节（非法序列）按一个字符计，保证循环推进、不卡死。
inline std::string utf8_truncate(const std::string& s, std::size_t max_chars) {
    std::size_t i = 0;
    std::size_t count = 0;
    while (i < s.size() && count < max_chars) {
        ++i; // 消费一个前导字节（含 ASCII）
        while (i < s.size() && (static_cast<unsigned char>(s[i]) & 0xC0u) == 0x80u) {
            ++i; // 跳过它的 0x80-0xBF 续字节（2/3/4 字节序列通吃）
        }
        ++count;
    }
    return s.substr(0, i);
}

// 大小写不敏感的包含判断（仅折叠 ASCII，中文按字节比较）。
// 资源浏览器与工程树搜索共用，避免两处各写一份逐字节循环。
inline bool contains_case_insensitive(std::string_view haystack, std::string_view needle) {
    if (needle.empty()) return true;
    if (needle.size() > haystack.size()) return false;
    const auto lower = [](char c) {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    };
    for (std::size_t i = 0; i + needle.size() <= haystack.size(); ++i) {
        bool same = true;
        for (std::size_t k = 0; k < needle.size(); ++k) {
            if (lower(haystack[i + k]) != lower(needle[k])) {
                same = false;
                break;
            }
        }
        if (same) return true;
    }
    return false;
}

} // namespace gal::util
