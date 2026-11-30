#include "gal/editor/core/ui_layout_command.h"

#include <utility>

namespace gal::editor::core {

EditUiLayoutCommand::EditUiLayoutCommand(gal::ir::Project* project, gal::ui::UiLayout before,
                                         gal::ui::UiLayout after, std::string label,
                                         std::string merge_key)
    : project_(project),
      before_(std::move(before)),
      after_(std::move(after)),
      label_(std::move(label)),
      key_(std::move(merge_key)) {}

std::string EditUiLayoutCommand::label() const {
    return label_.empty() ? "修改界面布局" : label_;
}

bool EditUiLayoutCommand::execute() {
    if (project_ == nullptr) return false;
    project_->ui = after_;
    return true;
}

bool EditUiLayoutCommand::undo() {
    if (project_ == nullptr) return false;
    project_->ui = before_;
    return true;
}

bool EditUiLayoutCommand::merge_with(const Command& next) {
    const auto* other = dynamic_cast<const EditUiLayoutCommand*>(&next);
    if (other == nullptr) return false;
    if (other->project_ != project_) return false;
    // 只吸收终态：起点（before_）保留第一条的，撤销才会回到"这次操作之前"。
    after_ = other->after_;
    return true;
}

std::string EditUiLayoutCommand::merge_key() const {
    return key_;
}

} // namespace gal::editor::core
