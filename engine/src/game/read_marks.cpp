#include "gal/game/read_marks.h"

#include "gal/core/json.h"
#include "gal/util/path_util.h"

#include <filesystem>
#include <fstream>
#include <vector>

namespace gal::game {

std::uint32_t ReadMarkStore::hash_of(const std::string& speaker, const std::string& text) {
    // 分隔符用 0x1F（单元分隔符）：正常对白里不会出现，
    // 避免 speaker="ab", text="c" 与 speaker="a", text="bc" 撞成同一 key。
    std::string key = speaker;
    key.push_back('\x1f');
    key += text;
    return static_cast<std::uint32_t>(std::hash<std::string>{}(key));
}

void ReadMarkStore::load(const std::string& path) {
    persisted_.clear();
    session_.clear();
    visited_progress_.clear();

    std::vector<unsigned char> bytes;
    if (!gal::util::read_file_bytes(path, &bytes) || bytes.empty()) return;
    const std::string text(bytes.begin(), bytes.end());

    gal::core::Json root;
    std::string error;
    if (!gal::core::JsonParser::parse(text, &root, &error)) return;
    if (const gal::core::Json* marks = root.find("marks");
        marks != nullptr && marks->type == gal::core::Json::Type::Array) {
        for (const gal::core::Json& item : marks->items) {
            // 负数/超范围（手改或损坏的存档）不做转换：double->uint32 的越界
            // 转换是未定义行为，宁可丢掉这一条。
            if (item.type == gal::core::Json::Type::Number && item.number >= 0.0 &&
                item.number <= 4294967295.0) {
                persisted_.insert(static_cast<std::uint32_t>(item.number));
            }
        }
    }
    // visited 是后加的字段：缺字段/类型不对都只意味着"还没有记录页数据"，不报错。
    if (const gal::core::Json* visited = root.find("visited");
        visited != nullptr && visited->type == gal::core::Json::Type::Array) {
        for (const gal::core::Json& item : visited->items) {
            if (item.type != gal::core::Json::Type::String || item.text.empty()) continue;
            std::string key = item.text;
            // v1 的键是裸的 "scene/node"：升级后按旧规则拆分再转成新键，
            // 否则老存档的记录页会全部变回"未到达"。
            if (key.find(':') == std::string::npos) {
                const std::size_t slash = key.rfind('/');
                if (slash == std::string::npos) {
                    key = progress_key(key, std::string());
                } else {
                    key = progress_key(key.substr(0, slash), key.substr(slash + 1));
                }
            }
            visited_progress_.insert(std::move(key));
        }
    }
}

bool ReadMarkStore::persist(const std::string& path) const {
    gal::core::Json marks = gal::core::Json::array();
    for (std::uint32_t value : persisted_) {
        marks.push(gal::core::Json::from_number(static_cast<double>(value)));
    }
    gal::core::Json visited = gal::core::Json::array();
    for (const std::string& key : visited_progress_) {
        visited.push(gal::core::Json::string(key));
    }
    gal::core::Json root = gal::core::Json::object();
    root.set("version", gal::core::Json::from_number(2.0));
    root.set("marks", std::move(marks));
    root.set("visited", std::move(visited));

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

bool ReadMarkStore::seen_before(std::uint32_t hash) const {
    return persisted_.count(hash) > 0;
}

void ReadMarkStore::mark_session(std::uint32_t hash) {
    session_.insert(hash);
}

std::string ReadMarkStore::progress_key(const std::string& scene_id,
                                        const std::string& node_id) {
    // 带长度前缀：否则 ("a/b","") 与 ("a","b") 会拼成同一个键，
    // 作者一旦用了带 / 的 id 就会误判"已到达"。
    return std::to_string(scene_id.size()) + ":" + scene_id + "/" +
           std::to_string(node_id.size()) + ":" + node_id;
}

void ReadMarkStore::mark_progress(const std::string& key) {
    if (!key.empty()) visited_progress_.insert(key);
}

bool ReadMarkStore::progress_seen(const std::string& key) const {
    return visited_progress_.count(key) > 0;
}

void ReadMarkStore::commit_session() {
    persisted_.insert(session_.begin(), session_.end());
    session_.clear();
}

} // namespace gal::game
