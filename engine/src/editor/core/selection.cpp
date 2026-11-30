#include "gal/editor/core/selection.h"

#include <algorithm>

namespace gal::editor::core {

void SelectionModel::set_single(EntityId id) {
    ids_.clear();
    ids_.push_back(id);
    active_ = id;
    notify();
}

void SelectionModel::toggle(EntityId id) {
    if (id == kInvalidEntity) return;
    const auto it = std::find(ids_.begin(), ids_.end(), id);
    if (it != ids_.end()) {
        ids_.erase(it);
        active_ = ids_.empty() ? kInvalidEntity : ids_.back();
    } else {
        ids_.push_back(id);
        active_ = id;
    }
    notify();
}

void SelectionModel::set_many(std::vector<EntityId> ids) {
    ids_ = std::move(ids);
    active_ = ids_.empty() ? kInvalidEntity : ids_.back();
    notify();
}

void SelectionModel::clear() {
    if (ids_.empty() && active_ == kInvalidEntity) return;
    ids_.clear();
    active_ = kInvalidEntity;
    notify();
}

bool SelectionModel::contains(EntityId id) const {
    return std::find(ids_.begin(), ids_.end(), id) != ids_.end();
}

void SelectionModel::add_listener(Listener listener) {
    if (listener) listeners_.push_back(std::move(listener));
}

void SelectionModel::notify() const {
    for (const auto& listener : listeners_) {
        listener(*this);
    }
}

} // namespace gal::editor::core
