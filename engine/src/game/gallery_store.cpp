#include "gal/game/gallery_store.h"

#include "gal/core/json.h"
#include "gal/game/read_marks.h"
#include "gal/util/path_util.h"

#include <filesystem>
#include <fstream>
#include <vector>

namespace gal::game {

namespace {

// 从 JSON 根里读一个字符串数组。字段缺失/类型不对都只意味着"还没有记录",
// 与 ReadMarkStore 的 visited 字段同一处理口径。
void read_string_array(const gal::core::Json& root, const char* key, std::set<std::string>* out) {
    if (out == nullptr) return;
    const gal::core::Json* array = root.find(key);
    if (array == nullptr || array->type != gal::core::Json::Type::Array) return;
    for (const gal::core::Json& item : array->items) {
        if (item.type != gal::core::Json::Type::String || item.text.empty()) continue;
        out->insert(item.text);
    }
}

gal::core::Json to_string_array(const std::set<std::string>& values) {
    gal::core::Json array = gal::core::Json::array();
    for (const std::string& value : values) {
        array.push(gal::core::Json::string(value));
    }
    return array;
}

} // namespace

std::string GalleryStore::ending_key(const std::string& scene_id,
                                     const std::string& node_id) {
    // 复用已读标记的键规则:长度前缀让 ("a/b","") 与 ("a","b") 不会撞键。
    return ReadMarkStore::progress_key(scene_id, node_id);
}

void GalleryStore::load(const std::string& path) {
    cgs_.clear();
    endings_.clear();

    std::vector<unsigned char> bytes;
    if (!gal::util::read_file_bytes(path, &bytes) || bytes.empty()) return;
    const std::string text(bytes.begin(), bytes.end());

    gal::core::Json root;
    std::string error;
    if (!gal::core::JsonParser::parse(text, &root, &error)) return;

    read_string_array(root, "cgs", &cgs_);
    read_string_array(root, "endings", &endings_);
}

bool GalleryStore::persist(const std::string& path) const {
    gal::core::Json root = gal::core::Json::object();
    root.set("version", gal::core::Json::from_number(1.0));
    root.set("cgs", to_string_array(cgs_));
    root.set("endings", to_string_array(endings_));

    const std::filesystem::path file_path = std::filesystem::u8path(path);
    std::error_code ec;
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    const std::string text = gal::core::json_dump(root);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
    return static_cast<bool>(out);
}

void GalleryStore::unlock_cg(const std::string& resource_id) {
    if (resource_id.empty()) return;
    cgs_.insert(resource_id);
}

bool GalleryStore::cg_unlocked(const std::string& resource_id) const {
    if (resource_id.empty()) return false;
    return cgs_.count(resource_id) > 0;
}

void GalleryStore::mark_ending(const std::string& scene_id, const std::string& node_id) {
    // 没有节点就谈不上"到达某个结局",忽略以免写入无意义的键。
    if (node_id.empty()) return;
    endings_.insert(ending_key(scene_id, node_id));
}

bool GalleryStore::ending_reached(const std::string& scene_id,
                                  const std::string& node_id) const {
    if (node_id.empty()) return false;
    return endings_.count(ending_key(scene_id, node_id)) > 0;
}

} // namespace gal::game