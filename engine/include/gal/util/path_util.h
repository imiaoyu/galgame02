#pragma once

// ---------------------------------------------------------------------------
// 路径工具（header-only）。
// 此前 ResourceManager 内部有一份 looks_like_path / join_path，工程校验器也需要
// 同样的判断，故上收为公共工具，避免两份实现逐渐漂移。
// ---------------------------------------------------------------------------

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // 防止 windows.h 定义 min/max 宏（会与 std::min/max 冲突）
#endif
#include <windows.h>
#endif

namespace gal::util {

// 形似路径：含分隔符或扩展名点号。用于区分"资源 id"与"直接写的相对路径"。
inline bool looks_like_path(const std::string& text) {
    return text.find('/') != std::string::npos ||
           text.find('\\') != std::string::npos ||
           text.find('.') != std::string::npos;
}

// 拼接根目录与相对路径，自动处理结尾分隔符与空串。
inline std::string join_path(const std::string& root, const std::string& path) {
    if (root.empty()) return path;
    if (path.empty()) return root;
    if (root.back() == '/' || root.back() == '\\') return root + path;
    return root + "/" + path;
}

// 文件是否存在。
// Windows 下资源目录常含中文，std::filesystem 的窄字符串重载按 ACP 解释会失败，
// 必须走 u8path 把 UTF-8 转成宽字符路径（与 texture_manager 的 _wfopen_s 同理）。
inline bool file_exists_utf8(const std::string& utf8_path) {
    if (utf8_path.empty()) return false;
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::u8path(utf8_path), ec);
}

// 读取整个文件（UTF-8 路径安全）。供需要自己解析格式的解码器使用，
// 避免它们退回到 fopen（dr_mp3 / stb 的 *_file 接口都会踩中文路径）。
inline bool read_file_bytes(const std::string& utf8_path, std::vector<unsigned char>* out) {
    if (out == nullptr || utf8_path.empty()) return false;
    std::ifstream in(std::filesystem::u8path(utf8_path), std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof();
}

// 从工程文件路径推导 assets 根目录：工程所在目录下的 assets/。
// 空路径（未保存/示例工程）回退到相对 cwd 的 "assets/"，保持既有行为。
// 返回带尾分隔符的目录（"…/assets/"），供 join_path / 磁盘写入直接使用。
// 为什么集中在这里：资源导入、ResourceManager 运行时解析、缺失检测必须用同一个根，
// 否则"导进了 A 工程的 assets，运行时按 B 的根找不到"。
inline std::string asset_root_for_project(const std::string& project_path) {
    const std::size_t slash = project_path.find_last_of("/\\");
    if (slash == std::string::npos) return "assets/";
    std::string dir = project_path.substr(0, slash);
    if (dir.empty()) return "assets/";
    return dir + "/assets/";
}

// 从 start_dir 向上逐级查找名为 assets 的子目录，找到返回该 assets 目录
// （带尾分隔符），找不到返回空串。跨平台：只用 file_exists_utf8，不依赖 SDL/Win32。
// 为什么需要：编辑器/播放器的 exe 常在 build-app/Debug 等深层目录，而示例工程
// （未保存，project_path 为空）的 asset_root_for_project 回退到相对 cwd 的 "assets/"，
// 那里往往没有 assets/ -> 背景图/立绘全退化成占位图形。真实图片在源码树 engine/assets/
// 下，需从 exe 目录向上回溯定位。调用方传 SDL_GetBasePath()（exe 所在目录）作 start_dir。
inline std::string find_assets_root_walkup(const std::string& start_dir) {
    std::string dir = start_dir;
    while (!dir.empty()) {
        const std::string candidate = join_path(dir, "assets");
        if (file_exists_utf8(candidate)) {
            std::string result = candidate;
            if (result.back() != '/' && result.back() != '\\') result += '/';
            return result;
        }
        const std::size_t up = dir.find_last_of("/\\");
        if (up == std::string::npos) break;
        dir = dir.substr(0, up);
    }
    return std::string();
}

// UTF-8 路径 -> 宽字符路径（供 std::filesystem / _wfopen 等宽字符 API 使用）。
// 为什么不用 std::filesystem::u8path：MSVC 的 u8path 在 Release + 中文路径下会触发
// fail-fast 崩溃（0xC0000409，实测），且 C++20 已弃用它。手动走 MultiByteToWideChar
// 完全可控，与项目「中文路径必须走宽字符」的既有约定一致。
inline std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
#ifdef _WIN32
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
    if (size <= 0) return std::wstring();
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                        &wide[0], size);
    return wide;
#else
    // 非 Windows 兜底：假定执行字符集即 UTF-8，逐字节扩展（Linux/macOS 常见）。
    return std::wstring(utf8.begin(), utf8.end());
#endif
}

// 复制统计：供调用方记日志/提示。
struct AssetCopyStats {
    int copied = 0;   // 成功复制
    int skipped = 0;  // 目标已存在且内容相同（保护作者改过的素材，也不重复复制）
    int failed = 0;   // 源缺失或复制失败（调用方记日志，不阻断保存）
};

// 把 relative_paths（相对 assets 根的路径，来自 project.resources[*].path）从 src_root
// 复制到 dst_root，让工程「自包含」——解决「模板工程另存到别处/发给别人后，因为那边
// 没有 assets/，背景立绘全退化成占位色块」。
//
// 纯文件操作，不依赖 Project/ImGui/SDL，因此 gal_core 的单测能直接覆盖它。
// 容错契约：单个文件缺失或复制失败只计入 failed（调用方记日志），绝不抛异常、
// 绝不阻断调用方（工程 JSON 已落盘）。中文/空格路径走 u8path 宽字符，否则
// copy_file 按 ACP 解释会失败。
// 不覆盖：目标已存在且内容相同则跳过（保护作者改过的素材，也不重复复制）。
inline AssetCopyStats copy_referenced_assets(const std::string& src_root,
                                             const std::string& dst_root,
                                             const std::vector<std::string>& relative_paths) {
    AssetCopyStats stats;
    if (src_root.empty() || dst_root.empty()) return stats;
    if (!file_exists_utf8(src_root)) return stats; // 无源 assets，整体跳过
    for (const std::string& rel : relative_paths) {
        if (rel.empty()) continue;
        const std::string src = join_path(src_root, rel);
        if (!file_exists_utf8(src)) {
            ++stats.failed; // 源文件不在（作者用了未导入的 id）——记一笔但不阻断
            continue;
        }
        const std::string dst = join_path(dst_root, rel);
        std::error_code ec;
        // 中文/空格路径必须走 u8path 宽字符，否则 copy_file 按 ACP 解释会失败。
        const std::filesystem::path src_fs = std::filesystem::u8path(src);
        const std::filesystem::path dst_fs = std::filesystem::u8path(dst);
        std::filesystem::create_directories(dst_fs.parent_path(), ec);
        // 目标已存在且大小相同则跳过（保护作者改过的素材，也不重复复制）。
        // 用 file_size 而非 equivalent：equivalent 在目标不存在时会抛异常，且
        // Windows 上 temp 目录的 8.3 短路径会让 equivalent 误判；大小比较稳健且够用
        // （素材是二进制图/音，同路径同大小基本就是同一份，误跳过的代价远小于重复复制）。
        if (file_exists_utf8(dst)) {
            const auto src_size = std::filesystem::file_size(src_fs, ec);
            const auto dst_size = std::filesystem::file_size(dst_fs, ec);
            if (!ec && src_size == dst_size) {
                ++stats.skipped;
                continue;
            }
        }
        if (std::filesystem::copy_file(src_fs, dst_fs,
                                       std::filesystem::copy_options::overwrite_existing, ec)) {
            ++stats.copied;
        } else {
            ++stats.failed;
        }
    }
    return stats;
}

// 让工程「自包含」用的跨平台文件读写：Windows 走 CreateFileW/WriteFile（宽字符安全，
// 绕开 MSVC 静态 CRT 的 ofstream 宽路径 bug），其他平台走 fstream 窄路径。

// 把 data 写入 utf8_path（覆盖）。返回是否成功。失败不抛异常。
inline bool write_file_utf8(const std::string& utf8_path,
                            const std::vector<unsigned char>& data) {
#ifdef _WIN32
    const std::wstring wide = utf8_to_wide(utf8_path);
    // CreateFileW 不创建中间目录：父目录不存在时报 ERROR_PATH_NOT_FOUND（gle=3）。
    // 中文/深层路径尤其容易踩——先确保父目录存在（已存在时 no-op）。
    std::error_code ec;
    const std::filesystem::path fs_path(wide);
    if (fs_path.has_parent_path()) {
        std::filesystem::create_directories(fs_path.parent_path(), ec);
    }
    HANDLE handle = CreateFileW(wide.c_str(), GENERIC_WRITE, 0, nullptr,
                                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    BOOL ok = TRUE;
    if (!data.empty()) {
        DWORD written = 0;
        ok = WriteFile(handle, data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
        if (ok && written != data.size()) ok = FALSE;
    }
    CloseHandle(handle);
    return ok != FALSE;
#else
    std::ofstream out(utf8_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
    return out.good();
#endif
}

// 读取 utf8_path 的全部内容到 out。返回是否成功。文件不存在/失败不抛异常。
inline bool read_file_bytes_wide(const std::string& utf8_path,
                                 std::vector<unsigned char>* out) {
    if (out == nullptr) return false;
    out->clear();
#ifdef _WIN32
    const std::wstring wide = utf8_to_wide(utf8_path);
    HANDLE handle = CreateFileW(wide.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(handle, &size)) { CloseHandle(handle); return false; }
    out->resize(static_cast<std::size_t>(size.QuadPart));
    DWORD read = 0;
    const BOOL ok = ReadFile(handle, out->data(), static_cast<DWORD>(out->size()), &read, nullptr);
    CloseHandle(handle);
    if (!ok) return false;
    out->resize(static_cast<std::size_t>(read));
    return true;
#else
    std::ifstream in(utf8_path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return in.good() || in.eof();
#endif
}

} // namespace gal::util
