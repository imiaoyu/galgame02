#include "gal/editor/core/command_bus.h"

namespace gal::editor::core {

bool CommandBus::dispatch(std::unique_ptr<Command> command) {
    if (command == nullptr) return false;
    if (!command->execute()) return false;
    push(std::move(command));
    return true;
}

bool CommandBus::dispatch_transient(std::unique_ptr<Command> command) {
    if (command == nullptr) return false;
    if (!command->execute()) return false;
    for (const auto& observer : observers_) {
        observer(*this, *command);
    }
    return true;
}

bool CommandBus::push(std::unique_ptr<Command> command) {
    if (command == nullptr) return false;

    // 尝试与栈顶合并（拖拽滑块等连续编辑）
    if (!undo_.empty()) {
        Command& top = *undo_.back();
        const std::string key = command->merge_key();
        if (!key.empty() && top.merge_key() == key && top.merge_with(*command)) {
            // 合并也算"产生新历史"：redo 栈里的旧快照已经与当前状态不连续，
            // 必须清掉，否则重做会把合并后的终态覆盖成旧值（审查 2.3）。
            redo_.clear();
            for (const auto& observer : observers_) {
                observer(*this, *command);
            }
            return true;
        }
    }

    undo_.push_back(std::move(command));
    redo_.clear();
    for (const auto& observer : observers_) {
        observer(*this, *undo_.back());
    }
    return true;
}

bool CommandBus::undo() {
    if (undo_.empty()) return false;
    std::unique_ptr<Command> command = std::move(undo_.back());
    undo_.pop_back();
    if (!command->undo()) {
        undo_.push_back(std::move(command));
        return false;
    }
    for (const auto& observer : observers_) {
        observer(*this, *command);
    }
    redo_.push_back(std::move(command));
    return true;
}

bool CommandBus::redo() {
    if (redo_.empty()) return false;
    std::unique_ptr<Command> command = std::move(redo_.back());
    redo_.pop_back();
    if (!command->execute()) {
        redo_.push_back(std::move(command));
        return false;
    }
    for (const auto& observer : observers_) {
        observer(*this, *command);
    }
    undo_.push_back(std::move(command));
    return true;
}

bool CommandBus::can_undo() const { return !undo_.empty(); }
bool CommandBus::can_redo() const { return !redo_.empty(); }

std::string CommandBus::undo_label() const {
    return undo_.empty() ? std::string() : undo_.back()->label();
}

std::string CommandBus::redo_label() const {
    return redo_.empty() ? std::string() : redo_.back()->label();
}

void CommandBus::add_observer(Observer observer) {
    if (observer) observers_.push_back(std::move(observer));
}

void CommandBus::clear_history() {
    undo_.clear();
    redo_.clear();
}

} // namespace gal::editor::core
