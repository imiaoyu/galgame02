#pragma once

// ---------------------------------------------------------------------------
// 路径工具（header-only）。
// 此前 ResourceManager 内部有一份 looks_like_path / join_path，工程校验器也需要
// 同样的判断，故上收为公共工具，避免两份实现逐渐漂移。
// ---------------------------------------------------------------------------

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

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

} // namespace gal::util
