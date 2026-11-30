#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gal::editor::core {

// 所有可撤销操作的统一接口。命令是唯一允许改动 IR 数据的入口。
class Command {
public:
    virtual ~Command() = default;

    virtual std::string label() const = 0;
    virtual bool execute() = 0;
    virtual bool undo() = 0;

    // 连续可合并的命令（如拖动滑块）合并成一条 undo 记录。
    // merge_with 应当把 next 的最终状态吸收到自身；next 已执行，无需再执行。
    virtual bool merge_with(const Command& next) {
        (void)next;
        return false;
    }

    // 合并分组键：仅当键相同且上一条命令允许合并时才尝试合并
    virtual std::string merge_key() const { return {}; }
};

class CommandBus {
public:
    using Observer = std::function<void(CommandBus&, const Command&)>;

    // 执行并记入历史
    bool dispatch(std::unique_ptr<Command> command);
    // 执行但不记入历史（预览态、拖拽中的临时值）
    bool dispatch_transient(std::unique_ptr<Command> command);

    bool undo();
    bool redo();
    bool can_undo() const;
    bool can_redo() const;
    std::string undo_label() const;
    std::string redo_label() const;

    void add_observer(Observer observer);
    void clear_history();
    std::size_t history_size() const { return undo_.size(); }

private:
    bool push(std::unique_ptr<Command> command);

    std::vector<std::unique_ptr<Command>> undo_;
    std::vector<std::unique_ptr<Command>> redo_;
    std::vector<Observer> observers_;
};

} // namespace gal::editor::core
