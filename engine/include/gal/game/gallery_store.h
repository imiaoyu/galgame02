#pragma once

// ---------------------------------------------------------------------------
// 画廊解锁记录(CG 鉴赏 + 结局表)。纯数据层:不引用 ImGui / SDL3 / GL。
//
// 两个集合分开存:
//   cgs_     —— 已解锁 CG,元素是工程资源表里的 image 资源 id。
//              存 id 而不是文件路径:作者重新导入素材、改路径时,解锁状态不该丢。
//   endings_ —— 已达成结局,元素是 "长度:scene_id/长度:node_id" 形式的键
//              (复用 ReadMarkStore::progress_key 的规则,见 ending_key())。
//              存键而不是标题:标题是作者随时会改的展示文案。
//
// 持久化仿 ReadMarkStore:同一套 core::Json + util::read_file_bytes,
// 文件缺失/JSON 损坏一律按空集处理,绝不阻断游戏。
// ---------------------------------------------------------------------------

#include <cstddef>
#include <set>
#include <string>

namespace gal::game {

class GalleryStore {
public:
    // 读回画廊记录。文件不存在 = 首次运行;JSON 损坏时按空集处理。
    void load(const std::string& path);

    // 写回 JSON。目录不存在时自动创建。返回是否写盘成功。
    bool persist(const std::string& path) const;

    // ---- CG ----
    // 空 id 直接忽略(背景未设置时资源 id 为空,不能因此解锁一个空条目)。
    void unlock_cg(const std::string& resource_id);
    bool cg_unlocked(const std::string& resource_id) const;
    std::size_t unlocked_cg_count() const { return cgs_.size(); }
    const std::set<std::string>& unlocked_cgs() const { return cgs_; }

    // ---- 结局 ----
    void mark_ending(const std::string& scene_id, const std::string& node_id);
    bool ending_reached(const std::string& scene_id, const std::string& node_id) const;
    const std::set<std::string>& endings() const { return endings_; }
    std::size_t ending_count() const { return endings_.size(); }

    // 结局键:与 ReadMarkStore::progress_key 完全一致(带长度前缀),
    // 保证含 "/" 的 id 也不会撞键。直接委派给那份实现,不另造一套规则。
    static std::string ending_key(const std::string& scene_id, const std::string& node_id);

private:
    std::set<std::string> cgs_;
    std::set<std::string> endings_;
};

} // namespace gal::game