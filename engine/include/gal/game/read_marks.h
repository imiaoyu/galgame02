#pragma once

// ---------------------------------------------------------------------------
// 已读台词标记（供「跳过已读」使用）。
//
// 语义分层是必需的：
//   persisted_ —— 上次启动前读过，决定「这一句现在能不能跳」
//   session_   —— 本次会话新读，只等待落盘
// 若把两者混在一起，刚读完的第一句立刻变成「已读」，首周目按住 Ctrl 会一路跳到底。
//
// 为什么存哈希而不是原文：几百句对白的全文会让标记文件膨胀到与工程同量级，
// 而 32 位哈希（约 4.3e9）在单作品量级下碰撞概率可以忽略；真要碰撞，
// 代价也只是「偶尔漏跳一句」，不影响正确性。
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <set>
#include <string>

namespace gal::game {

class ReadMarkStore {
public:
    // 文件不存在 = 首次运行；JSON 损坏时按空集处理，绝不阻断游戏。
    void load(const std::string& path);

    // 写回 JSON。目录不存在时自动创建。
    bool persist(const std::string& path) const;

    // 只查持久集合：本次会话刚读的不算。
    bool seen_before(std::uint32_t hash) const;

    void mark_session(std::uint32_t hash);

    // 会话标记并入持久集合（退出或切换工程时调用）。
    void commit_session();

    std::size_t persisted_count() const { return persisted_.size(); }

    // 到访过的剧情位置（记录页的数据来源）。键是 "长度:scene_id/长度:node_id"
    // （progress_key 生成；带长度前缀是为了让含 "/" 的 id 也不会撞键），
    // 不用标题：标题是作者随时会改的展示文案，拿它做键会让"已到达"在改标题后全部丢失。
    // 与已读标记同文件；老文件没有 visited 字段时按空集处理。
    static std::string progress_key(const std::string& scene_id, const std::string& node_id);
    void mark_progress(const std::string& key);
    bool progress_seen(const std::string& key) const;
    const std::set<std::string>& visited_progress() const { return visited_progress_; }

    static std::uint32_t hash_of(const std::string& speaker, const std::string& text);

private:
    std::set<std::uint32_t> persisted_;
    std::set<std::uint32_t> session_;
    std::set<std::string> visited_progress_;
};

} // namespace gal::game
