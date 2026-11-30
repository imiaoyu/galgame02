#pragma once

#include "gal/editor/core/command_bus.h"
#include "gal/ir/value.h"

#include <string>

namespace gal::editor::core {

// 可编辑对象：Inspector 通过它读写字段。文档模型接入后由它实现。
//
// 刻意返回"值"而不是字段指针：IR 里字段是 std::string / int64_t 等成员，
// 没有能安全暴露出去的 Value 槽位。若返回指针就只能造假值，
// 属性面板的编辑也就写不回真实数据。所以改成 get/set 一对可写句柄。
class IEditable {
public:
    virtual ~IEditable() = default;
    virtual std::string type_name() const = 0;
    // 读取字段当前值；字段不存在返回 false
    virtual bool get_field(const std::string& field_name, gal::ir::Value* out) const = 0;
    // 写入字段；字段不存在或只读返回 false
    virtual bool set_field(const std::string& field_name, const gal::ir::Value& value) = 0;
};

// 修改单个字段值的命令。
// 拖动滑块这类连续编辑通过 merge_with 合并成一条 undo 记录。
class SetFieldCommand : public Command {
public:
    SetFieldCommand(IEditable* target, std::string field_name, gal::ir::Value new_value);

    std::string label() const override;
    bool execute() override;
    bool undo() override;
    bool merge_with(const Command& next) override;
    std::string merge_key() const override;

private:
    IEditable* target_ = nullptr;
    std::string field_;
    gal::ir::Value before_;
    gal::ir::Value after_;
    bool has_before_ = false;
};

} // namespace gal::editor::core
