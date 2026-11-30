#pragma once

// ---------------------------------------------------------------------------
// 导出前校验（纯逻辑，header-only，不依赖 ImGui / SDL3 / Win32）。
//
// 真正的打包交给 tools/export_player.py；编辑器只在按下「一键导出」前用这里
// 的纯函数判断「现在能不能导、导出来会不会是个坏包」：
//   - 工程名能否安全映射成导出目录名（与脚本 safe_dir_name 同规则）
//   - 导出目录落在哪（dist/<目录名>）
//   - gal_player.exe 是否依赖 MSVC 调试运行库（Debug 包在别人机器上打不开）
//   - 工程引用的资源文件是否都还在磁盘上（缺失会导出成黑屏）
// 抽成纯函数是为了能进 gal_engine_tests：GUI 流程无法无头验证，
// 但「会不会打出坏包」的判断必须可测。
// ---------------------------------------------------------------------------

#include "gal/ir/ir_document.h"

#include <cctype>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace gal::editor::core {

// 转小写（仅 ASCII 字母）：DLL 名大小写不敏感，比较前先归一。
inline std::string ascii_lower(const std::string& text) {
    std::string out = text;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

// MSVC 调试版运行库：vcruntime140d / vcruntime140_1d / msvcp140d / concrt140d / ucrtbased。
// 与 tools/export_player.py 的 DEBUG_CRT_PATTERN 同规则：
//   前缀是 (vcruntime|msvcp|concrt|ucrtbase)，名字以 d.dll 结尾。
// 刻意不用 std::regex：函数局部 static regex 对象体积大，放进 /GS 栈检查严的
// 测试目标里会直接栈溢出崩掉（实测 exit code 3）。纯字符串比较足够、可测、无依赖。
inline bool is_debug_crt_dll(const std::string& dll_name) {
    static const char* kPrefixes[] = {"vcruntime", "msvcp", "concrt", "ucrtbase"};
    const std::string lowered = ascii_lower(dll_name);
    // 去掉可能混进的路径分隔符，只看文件名本身
    const std::size_t slash = lowered.find_last_of("/\\");
    const std::string name = (slash == std::string::npos) ? lowered : lowered.substr(slash + 1);
    if (name.size() < 6) return false;
    // 以 d.dll 结尾（调试版运行库标记），且不是 d3dcompiler_47.dll 这类误伤
    if (name.compare(name.size() - 5, 5, "d.dll") != 0) return false;
    for (const char* prefix : kPrefixes) {
        if (name.compare(0, std::strlen(prefix), prefix) == 0) return true;
    }
    return false;
}

// 工程名 -> 安全目录名：只保留字母/数字/中文/下划线/连字符，连续的非法字符压缩成一个 '_'。
// 与脚本 safe_dir_name 的正则 [^\w\u4e00-\u9fff-]+ 同规则（注意 + 压缩连续非法字符），
// 这样编辑器预估的输出路径与脚本实际产出一致，「打开文件夹」按钮才不会指错地方。
// 空名回退 "galgame"（与脚本一致）。
inline std::string safe_export_dir_name(const std::string& project_name) {
    std::string cleaned;
    cleaned.reserve(project_name.size());
    bool in_run = false; // 是否正处在一串非法字符中，压缩成一个 '_'
    // 按 UTF-8 码点扫描：放行 ASCII 词字符、连字符，以及 CJK 统一表意区间/扩展 A。
    // 其余（空格、标点、路径分隔符）换 '_'，避免工程名里的分隔符逃出 dist。
    auto push_invalid = [&]() {
        if (!in_run) { cleaned += '_'; in_run = true; }
    };
    for (std::size_t i = 0; i < project_name.size();) {
        const unsigned char byte = static_cast<unsigned char>(project_name[i]);
        if (byte < 0x80) {
            const char c = static_cast<char>(byte);
            if ((std::isalnum(static_cast<unsigned char>(c)) != 0) || c == '_' || c == '-') {
                cleaned += c;
                in_run = false;
            } else {
                push_invalid();
            }
            ++i;
            continue;
        }
        // 多字节序列：解出码点，落在 CJK 基本区/扩展 A 就原样保留，否则算非法字符。
        int length = 0;
        std::uint32_t codepoint = 0;
        if ((byte & 0xE0) == 0xC0) { length = 2; codepoint = byte & 0x1F; }
        else if ((byte & 0xF0) == 0xE0) { length = 3; codepoint = byte & 0x0F; }
        else if ((byte & 0xF8) == 0xF0) { length = 4; codepoint = byte & 0x07; }
        else { push_invalid(); ++i; continue; }

        if (i + length > project_name.size()) { push_invalid(); ++i; continue; }
        bool valid = true;
        for (int k = 1; k < length; ++k) {
            const unsigned char cont = static_cast<unsigned char>(project_name[i + k]);
            if ((cont & 0xC0) != 0x80) { valid = false; break; }
            codepoint = (codepoint << 6) | (cont & 0x3F);
        }
        const bool cjk = (codepoint >= 0x4E00 && codepoint <= 0x9FFF) ||
                         (codepoint >= 0x3400 && codepoint <= 0x4DBF);
        if (valid && cjk) {
            cleaned.append(project_name, i, static_cast<std::size_t>(length));
            in_run = false;
        } else {
            push_invalid();
        }
        i += static_cast<std::size_t>(length);
    }
    // 去首尾下划线
    while (!cleaned.empty() && cleaned.front() == '_') cleaned.erase(cleaned.begin());
    while (!cleaned.empty() && cleaned.back() == '_') cleaned.pop_back();
    return cleaned.empty() ? "galgame" : cleaned;
}

// 导出目录：dist/<安全目录名>。root 为仓库/engine 根（含 dist 与 tools 的那一级）。
inline std::string export_output_dir(const std::string& engine_root,
                                     const std::string& project_name) {
    std::string root = engine_root;
    while (!root.empty() && (root.back() == '/' || root.back() == '\\')) root.pop_back();
    if (!root.empty() && !project_name.empty()) return root + "/dist/" + safe_export_dir_name(project_name);
    return std::string();
}

// 从 dumpbin /DEPENDENTS 的输出里提取依赖的 DLL 名。
// 注意不能用 text 模式按 UTF-8 解码：dumpbin 在中文 Windows 下输出 GBK 字节，
// 解码失败会丢掉所有行；这里只取 ASCII 名字，按字节逐行扫即可。
// 只认「整行去空白后就是 xxx.dll」的行，跳过 Summary 段（".text" 等）与说明行。
inline std::vector<std::string> parse_dependents_output(const std::string& dumpbin_output) {
    std::vector<std::string> names;
    std::string current;
    // 把一行收尾：去空白 -> 判断是否形如 xxx.dll
    auto flush_line = [&]() {
        std::string name;
        for (const char c : current) {
            if (c == ' ' || c == '\t' || c == '\r') continue;
            name += c;
        }
        current.clear();
        if (name.size() <= 4) return;
        if (ascii_lower(name.substr(name.size() - 4)) != ".dll") return;
        names.push_back(name);
    };
    for (const char c : dumpbin_output) {
        if (c == '\n') flush_line();
        else current += c;
    }
    flush_line();
    return names;
}

// exe 依赖里是否含调试版运行库（含则返回那些 DLL 名）。空列表 = 干净的 Release 包。
inline std::vector<std::string> debug_crt_dependencies(const std::string& dumpbin_output) {
    std::vector<std::string> found;
    for (const std::string& name : parse_dependents_output(dumpbin_output)) {
        if (is_debug_crt_dll(name)) found.push_back(name);
    }
    return found;
}

// 工程引用但磁盘上已不存在的资源：返回相对 asset_root 的缺失路径列表。
// 与资源浏览器/校验面板同一判断思路（root + path 后查文件），导出前拦一道，
// 否则打包出的 assets 缺图，玩家看到的是占位色而不是作者调好的画面。
inline std::vector<std::string> find_missing_resources(const ir::Project& project,
                                                       const std::string& asset_root) {
    std::vector<std::string> missing;
    for (const ir::Resource& resource : project.resources) {
        if (resource.path.empty()) continue;
        std::string full = asset_root;
        if (!full.empty() && full.back() != '/' && full.back() != '\\') full += '/';
        full += resource.path;
        // u8path + exists 在路径含非法字符/权限受限时会抛 filesystem_error，
        // 导出向导是「尽力预检」，抛异常比漏检更糟：视为读不到，记进缺失列表。
        bool readable = false;
        try {
            std::error_code ec;
            readable = std::filesystem::exists(std::filesystem::u8path(full), ec);
            if (ec) readable = false;
        } catch (...) {
            readable = false;
        }
        if (!readable) missing.push_back(resource.path);
    }
    return missing;
}

} // namespace gal::editor::core
