#include "gal/editor/core/ui_edit_session.h"

#include "gal/editor/core/ui_layout_command.h"

#include <utility>

namespace gal::editor::core {
namespace {

std::string label_for(UiEditSession::Kind kind, const std::string& name) {
    switch (kind) {
        case UiEditSession::Kind::Move: return "界面：移动「" + name + "」";
        case UiEditSession::Kind::Resize: return "界面：缩放「" + name + "」";
        case UiEditSession::Kind::Property: return "界面：调整「" + name + "」";
        case UiEditSession::Kind::None: break;
    }
    return "修改界面布局";
}

} // namespace

void UiEditSession::begin(Kind kind, std::string element_id, std::string element_label,
                          std::string key, const gal::ui::UiLayout& snapshot) {
    // 已在事务中就不动：拖动过程中重复调用 begin 会把"拖到一半"当成起点。
    if (active() || kind == Kind::None) return;
    kind_ = kind;
    element_id_ = std::move(element_id);
    element_label_ = std::move(element_label);
    key_ = std::move(key);
    before_ = snapshot;
}

bool UiEditSession::commit(gal::ir::Project* project, CommandBus& bus) {
    if (!active() || project == nullptr) {
        cancel();
        return false;
    }

    const Kind kind = kind_;
    const std::string label = label_for(kind, element_label_);
    const std::string key = key_;
    gal::ui::UiLayout before = std::move(before_);

    // 先清状态再比较：commit 内部可能触发观察者回调，重入时不应看到半个事务。
    cancel();

    // 与一次性操作共用同一段"有变化才派发"逻辑，避免两处 diff 判定慢慢走偏。
    return dispatch_layout_change(project, bus, std::move(before), label, key);
}

void UiEditSession::cancel() {
    kind_ = Kind::None;
    element_id_.clear();
    element_label_.clear();
    key_.clear();
    before_ = gal::ui::UiLayout{};
}

bool dispatch_layout_change(gal::ir::Project* project, CommandBus& bus,
                            gal::ui::UiLayout before, const std::string& label,
                            std::string merge_key) {
    if (project == nullptr) return false;
    if (project->ui.to_json() == before.to_json()) return false;
    bus.dispatch(std::make_unique<EditUiLayoutCommand>(project, std::move(before), project->ui,
                                                       label, std::move(merge_key)));
    return true;
}

} // namespace gal::editor::core
