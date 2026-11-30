#pragma once

#include <cstdint>
#include <functional>
#include <vector>

namespace gal::editor::core {

using EntityId = std::uint64_t;

inline constexpr EntityId kInvalidEntity = 0;

// 选区模型：支持单选、多选与"活动项"（最后一次被点选的实体）。
class SelectionModel {
public:
    using Listener = std::function<void(const SelectionModel&)>;

    void set_single(EntityId id);
    void toggle(EntityId id);
    void set_many(std::vector<EntityId> ids);
    void clear();

    bool contains(EntityId id) const;
    bool empty() const { return ids_.empty(); }
    std::size_t size() const { return ids_.size(); }
    const std::vector<EntityId>& ids() const { return ids_; }
    EntityId active() const { return active_; }

    void add_listener(Listener listener);

private:
    void notify() const;

    std::vector<EntityId> ids_;
    EntityId active_ = kInvalidEntity;
    std::vector<Listener> listeners_;
};

} // namespace gal::editor::core
