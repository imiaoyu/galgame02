#include "gal/editor/core/set_field_command.h"

#include <utility>

namespace gal::editor::core {

SetFieldCommand::SetFieldCommand(IEditable* target, std::string field_name, gal::ir::Value new_value)
    : target_(target), field_(std::move(field_name)), after_(std::move(new_value)) {}

std::string SetFieldCommand::label() const {
    return "修改字段：" + field_;
}

bool SetFieldCommand::execute() {
    if (target_ == nullptr) return false;
    // 只在第一次执行时抓 before：重做时要回到"最初那次编辑之前"的状态，
    // 若每次都重新抓，撤销一次后再重做就会把中间值当成原始值。
    if (!has_before_) {
        gal::ir::Value before;
        if (!target_->get_field(field_, &before)) return false;
        before_ = std::move(before);
        has_before_ = true;
    }
    return target_->set_field(field_, after_);
}

bool SetFieldCommand::undo() {
    if (target_ == nullptr || !has_before_) return false;
    return target_->set_field(field_, before_);
}

bool SetFieldCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const SetFieldCommand*>(&next);
    if (other == nullptr) return false;
    if (other->target_ != target_ || other->field_ != field_) return false;
    after_ = other->after_;
    return true;
}

std::string SetFieldCommand::merge_key() const {
    if (target_ == nullptr) return {};
    return "set_field:" + target_->type_name() + "/" + field_;
}

} // namespace gal::editor::core
