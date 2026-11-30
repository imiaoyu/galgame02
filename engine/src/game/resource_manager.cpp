#include "gal/game/resource_manager.h"

#include "gal/util/color_util.h"
#include "gal/util/string_util.h"

#include <cstddef>
#include <functional>

namespace gal::game {
namespace {

// 8 色低饱和柔和色板，避开纯黑/纯白。数组元素为 RGB。
struct Rgb {
    unsigned char r;
    unsigned char g;
    unsigned char b;
};

const Rgb kPalette[8] = {
    {163, 184, 204}, // 雾蓝
    {196, 178, 168}, // 暖灰
    {170, 196, 170}, // 淡绿
    {204, 188, 164}, // 沙色
    {184, 170, 204}, // 淡紫
    {204, 168, 184}, // 淡粉
    {168, 196, 196}, // 淡青
    {196, 196, 168}, // 苔黄
};

} // namespace

void ResourceManager::register_project(const ir::Project& project) {
    index_.clear();
    for (const ir::Resource& resource : project.resources) {
        if (!resource.id.empty()) {
            index_[resource.id] = resource;
        }
    }
}

void ResourceManager::set_root(const std::string& root_dir) {
    root_dir_ = root_dir;
}

std::string ResourceManager::resolve(const std::string& resource_id) const {
    const auto it = index_.find(resource_id);
    if (it != index_.end()) {
        return join_path(root_dir_, it->second.path);
    }
    if (looks_like_path(resource_id)) {
        return resource_id;
    }
    return std::string();
}

bool ResourceManager::exists(const std::string& resource_id) const {
    return gal::util::is_readable_file(resolve(resource_id));
}

std::string ResourceManager::type_of(const std::string& resource_id) const {
    const auto it = index_.find(resource_id);
    return it == index_.end() ? std::string() : it->second.type;
}

unsigned int ResourceManager::placeholder_tint(const std::string& resource_id) {
    const std::size_t slot = std::hash<std::string>{}(resource_id) % 8u;
    const Rgb& color = kPalette[slot];
    // 统一用 color_util 打包 IM_COL32(0xAABBGGRR)，不再手写位运算。
    return gal::util::rgb_to_imcol32(color.r, color.g, color.b, 255);
}

const std::map<std::string, ir::Resource>& ResourceManager::index() const {
    return index_;
}

bool ResourceManager::looks_like_path(const std::string& text) {
    return text.find('/') != std::string::npos ||
           text.find('\\') != std::string::npos ||
           text.find('.') != std::string::npos;
}

std::string ResourceManager::join_path(const std::string& root, const std::string& path) {
    if (root.empty()) {
        return path;
    }
    if (path.empty()) {
        return root;
    }
    if (root.back() == '/' || root.back() == '\\') {
        return root + path;
    }
    return root + "/" + path;
}

} // namespace gal::game
