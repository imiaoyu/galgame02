#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/panel/panel.h"
#include "gal/editor/ui_imgui/widgets_asset.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string_view>

namespace gal::editor::ui_imgui {

// 剧情编辑面板：把选区索引（1-based）映射为当前场景的节点，编辑其 title 与 Action 序列。
//
// Project* 由集成方注入，面板不持有、不复制工程数据。
// Action 的增删改一律经 CommandBus（Append/Remove/Move/SetActionField），因此可撤销；
// 文本输入采用「实时写 IR、失焦时回滚并派发命令」的模式，保证输入过程不卡顿，
// 同时 Ctrl+Z 退回的是本次编辑之前的值，而不是退一个字。
class DialogueEditorPanel : public panel::Panel {
public:
    explicit DialogueEditorPanel(gal::ir::Project* project);

    panel::PanelId id() const override { return panel::PanelId::DialogueTable; }
    std::string_view title() const override { return "剧情编辑"; }

    void draw(core::AppContext& context) override;

    // 注入缩略图查询回调（resource_id -> 解码纹理）。宿主在注册面板后调用；
    // 未注入时资源字段仍可编辑，只是缩略图回退为占位色块。
    void set_thumbnail_lookup(AssetThumbnailLookup lookup) { thumbnail_ = std::move(lookup); }

private:
    // 文本/数值控件「编辑前的值」，键是 ImGui 控件 ID。
    // 不能用单个槽：点上面控件时，另一个控件会在同一帧失焦并提交，
    // 单槽会让它拿到上面控件的 before，把标题文本写进对白。
    std::map<unsigned int, std::string> pending_text_;
    std::map<unsigned int, double> pending_number_;
    // 说话人「手动输入」弹窗的状态：同一时刻只可能有一个弹窗，
    // 缓冲里存正在输入的临时说话人文本，确定时写回并派发命令。
    std::string manual_speaker_buf_;
    bool manual_speaker_open_ = false;
    // 作用域 key（场景/节点/工程代次）：切换时清空 pending，避免旧值跨对象提交。
    std::string pending_scope_;
    void clear_pending(const std::string& scope);

    // 返回 true 表示用户点击了删除按钮，调用方负责派发 RemoveActionCommand。
    // scene 既用于节点引用下拉，也作为命令的定位上下文（节点 id 定位）。
    bool draw_action(core::AppContext& context, gal::ir::Scene& scene, gal::ir::Node& node,
                     std::size_t index, bool alternate);

    gal::ir::Project* project_ = nullptr;
    // 资源字段缩略图查询回调，见 set_thumbnail_lookup。不持有工程/纹理数据。
    AssetThumbnailLookup thumbnail_;
};

} // namespace gal::editor::ui_imgui
