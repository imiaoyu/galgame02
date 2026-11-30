#include "gal/editor/core/resource_commands.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace gal::editor::core {
namespace {

// 大小写不敏感的扩展名匹配。仅折叠 ASCII，中文按字节比较。
bool equals_ignore_case(const std::string& a, const char* b) {
    if (a.size() != std::char_traits<char>::length(b)) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char ca = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
        const char cb = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
        if (ca != cb) return false;
    }
    return true;
}

// 取扩展名（不含点号，已折叠为小写）。无扩展名返回空串。
std::string extension_lower(const std::string& file_name) {
    const std::size_t dot = file_name.find_last_of('.');
    if (dot == std::string::npos || dot + 1 == file_name.size()) return {};
    std::string ext = file_name.substr(dot + 1);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

} // namespace

std::string resource_type_from_extension(const std::string& file_name) {
    const std::string ext = extension_lower(file_name);
    if (equals_ignore_case(ext, "png") || equals_ignore_case(ext, "jpg")
        || equals_ignore_case(ext, "jpeg")) {
        return "image";
    }
    if (equals_ignore_case(ext, "mp3") || equals_ignore_case(ext, "ogg")
        || equals_ignore_case(ext, "wav")) {
        return "audio";
    }
    return {}; // 不支持的类型，调用方跳过
}

std::string asset_base_name(const std::string& path) {
    const std::size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string sanitize_resource_id(const std::string& file_name) {
    // 先去目录再去扩展名
    std::string name = asset_base_name(file_name);
    const std::size_t dot = name.find_last_of('.');
    if (dot != std::string::npos) name = name.substr(0, dot);

    // 逐字节清洗：ASCII 的字母/数字/下划线保留；其余 ASCII（空格、标点、'-' 等）
    // 一律替换为 '_'；>=0x80 的字节属于 UTF-8 多字节序列（中文等），原样保留，
    // 与工程既有的中文资源 id / 中文路径能力一致。
    std::string out;
    out.reserve(name.size());
    for (char ch : name) {
        const unsigned char c = static_cast<unsigned char>(ch);
        const bool ascii_word = (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z')
            || (c >= 'a' && c <= 'z') || c == '_';
        if (ascii_word) {
            out.push_back(ch);
        } else if (c >= 0x80u) {
            out.push_back(ch); // UTF-8 续字节/多字节字符，保留
        } else {
            out.push_back('_');
        }
    }

    // 去掉首尾多余下划线，避免出现 "_图片_"
    while (!out.empty() && out.front() == '_') out.erase(out.begin());
    while (!out.empty() && out.back() == '_') out.pop_back();

    // 全被清洗掉（如文件名是 "----"）时给个兜底 id，保证非空
    return out.empty() ? std::string("asset") : out;
}

std::string make_unique_resource_id(const std::string& file_name,
                                    const gal::ir::Project& project) {
    const std::string base = sanitize_resource_id(file_name);

    // 先查 base 是否已被占用；空闲直接用，避免无谓地拼后缀。
    const auto exists = [&project](const std::string& id) {
        for (const gal::ir::Resource& r : project.resources) {
            if (r.id == id) return true;
        }
        return false;
    };
    if (!exists(base)) return base;

    for (int suffix = 2;; ++suffix) {
        const std::string candidate = base + "_" + std::to_string(suffix);
        if (!exists(candidate)) return candidate;
    }
}

AddResourceCommand::AddResourceCommand(gal::ir::Project* project, gal::ir::Resource resource)
    : project_(project), resource_(std::move(resource)) {}

std::string AddResourceCommand::label() const {
    return "导入资源：" + resource_.id;
}

bool AddResourceCommand::execute() {
    if (project_ == nullptr) return false;
    project_->resources.push_back(resource_);
    index_ = project_->resources.size() - 1;
    captured_ = true;
    return true;
}

bool AddResourceCommand::undo() {
    if (project_ == nullptr || !captured_) return false;
    // 下标越界说明工程已被整体替换/其它命令改动，安全失败而非 UAF。
    if (index_ >= project_->resources.size()) return false;
    if (project_->resources[index_].id != resource_.id) return false; // 不再是当初那条
    project_->resources.erase(project_->resources.begin()
                              + static_cast<std::ptrdiff_t>(index_));
    return true;
    // 注意：这里只移除资源表条目，**不删除已复制到 assets/ 的文件**。
    // 撤销语义是"回到没导入这条记录"，素材留在磁盘对作者无害，
    // 贸然删文件反而可能打断已引用它的节点（悬空引用）。
}

} // namespace gal::editor::core