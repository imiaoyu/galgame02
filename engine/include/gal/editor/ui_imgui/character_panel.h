#pragma once

// ---------------------------------------------------------------------------
// 角色设定面板：工程角色表（Project::characters）的可视化与集中编辑。
//
// 作者在此新增/删除/编辑角色（id、显示名、姓名颜色、立绘、描述），写对白时
// 说话人下拉的候选就来自这张表。所有改动走 CommandBus（AddCharacterCommand /
// RemoveCharacterCommand / SetCharacterFieldCommand），可撤销可重做。
//
// Project* 由集成方注入，面板不持有、不复制工程数据（与资源浏览器同款约定）。
// ---------------------------------------------------------------------------

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/character_commands.h"
#include "gal/editor/panel/panel.h"
#include "gal/editor/ui_imgui/widgets_asset.h"
#include "gal/ir/ir_document.h"

#include <cstddef>
#include <map>
#include <string>
#include <string_view>

namespace gal::editor::ui_imgui {

class CharacterPanel : public panel::Panel {
public:
    explicit CharacterPanel(gal::ir::Project* project);

    panel::PanelId id() const override { return panel::PanelId::Characters; }
    std::string_view title() const override { return "角色"; }

    void draw(core::AppContext& context) override;

    // 注入缩略图查询回调（resource_id -> 解码纹理）。宿主在注册面板后调用；
    // 未注入时立绘资源字段仍可编辑，只是缩略图回退为占位色块。
    void set_thumbnail_lookup(AssetThumbnailLookup lookup) { thumbnail_ = std::move(lookup); }

private:
    // 画角色列表（左侧）：色块 + 显示名 + id + 立绘。返回是否点了删除。
    void draw_character_list(core::AppContext& context);
    // 画选中角色的编辑区（下方）：id / 显示名 / 颜色 / 立绘 / 描述 + 删除。
    void draw_editor(core::AppContext& context);
    // 画"删除确认"弹窗（含 N 处对白引用提示）。删除会重建 vector，故延迟到帧末执行。
    void draw_delete_confirm(core::AppContext& context);
    // 立绘下拉：从工程 resources 里筛图片资源供选，附带"（无）"清空。返回是否改动。
    bool sprite_combo(const char* id, std::string* value, std::string* before);

    gal::ir::Project* project_ = nullptr;
    // 立绘资源字段缩略图查询回调，见 set_thumbnail_lookup。不持有工程/纹理数据。
    AssetThumbnailLookup thumbnail_;

    std::size_t selected_ = 0; // 当前选中角色下标；>= size 表示未选中
    // 文本/颜色控件「编辑前的值」，键是 ImGui 控件 ID（与剧情编辑面板同款，
    // 避免点上一个控件时另一个控件同帧失焦提交、拿到错误的 before）。
    // 值里必须带上激活时的角色下标：切换角色复用同一套控件 ID，只记 ImGuiID
    // 会在"编辑 A 后点走 B"时把提交路由到 B（或因为清空 map 而丢掉这条命令）。
    // 颜色也存 hex 串：拖动期间实时写 IR（hex 本就是 8bit 精度，无损失），
    // 失焦时回滚并派发一条 SetCharacterFieldCommand。
    struct PendingEdit {
        std::size_t index = 0;
        std::string before;
    };
    std::map<unsigned int, PendingEdit> pending_before_;

    std::ptrdiff_t pending_delete_ = -1; // 待删除角色下标，-1 = 无；帧末在弹窗里确认
    // 点击删除时角色的 id：弹窗是跨帧的，期间作者仍可能按 Ctrl+Z（编辑器级快捷键
    // 不受 ImGui 模态限制），下标会被撤销/重做挪位。确认前用 id 重新定位，
    // 定位不到就放弃删除，绝不在旧下标上盲删另一个角色。
    std::string pending_delete_id_;
};

} // namespace gal::editor::ui_imgui
