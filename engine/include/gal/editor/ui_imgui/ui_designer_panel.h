#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/ui_edit_session.h"
#include "gal/editor/panel/panel.h"
#include "gal/ir/ir_document.h"
#include "gal/game/audio_bus.h"
#include "gal/game/runtime_stage.h"
#include "gal/ui/ui_layout.h"

#include <functional>
#include <string>

namespace gal::editor::ui_imgui {

// 界面设计器：可视化调整对白场景元素（对话框底板 / 姓名框 / 对白区 / 选项组 / 推进提示），
// 以及五个窗口面板与它们对应的屏幕数据（标题 / Esc / 存档 / 设置 / 回看）。
//
// 与 NodeGraphPanel 同一套路：面板只持有 Project*，不缓存任何布局数据，
// 每次 draw 都直接从 project_->ui 读、改完立刻写回，避免"预览与数据两份真相"。
//
// 撤销：改动走「事务」而不是逐帧命令。交互开始时快照整份 UiLayout，
// 松开/失焦时若数据真的变了才向 CommandBus 提交一条 EditUiLayoutCommand，
// 因此一次拖动 = 一条历史记录，Ctrl+Z 回到拖动前，而不是退一帧。
// 本轮开始不再直写 project_->ui 而不留痕。
class UiDesignerPanel : public panel::Panel {
public:
    explicit UiDesignerPanel(gal::ir::Project* project);

    panel::PanelId id() const override { return panel::PanelId::UiDesigner; }
    std::string_view title() const override { return "界面设计"; }

    void draw(core::AppContext& context) override;

    // 注入纹理查询回调（与 RuntimeStage / PreviewPanel 同一份管线）：
    // 设计器预览九宫格贴图底板时，用它把资源名解析成 StageTexture 画出来，
    // 保证"预览切法/贴图 == 实机"。未注入时预览只画纯色底板 + 切片示意线。
    void set_texture_lookup(game::TextureLookup lookup) { texture_lookup_ = std::move(lookup); }

    // 注入滤镜设置回调（与 RuntimeStage 同一份舞台）：「滤镜」模式下拖滑杆/切开关时，
    // 经此回调把 ScreenFilterSettings 写进舞台，预览立刻反映滤镜效果。
    // 未注入时滤镜控件仍可画，但只改本地面板副本、不影响实际预览/实机。
    void set_filter_settings_callback(
        std::function<void(const gal::ui::ScreenFilterSettings&)> cb) {
        filter_set_ = std::move(cb);
    }

    // 注入 BGM 交叉淡出时长回调（与 set_filter_settings_callback 同一套路）：
    // 「滤镜」模式（演出可调区）里拖"BGM 交叉淡出时长"滑杆时，经此回调把毫秒值写进 AudioBus，
    // 下一次剧情切 BGM 即用新时长，无需重启。未注入时滑杆仍可画，只改本地面板副本。
    void set_bgm_crossfade_ms_callback(std::function<void(float)> cb) {
        bgm_crossfade_set_ = std::move(cb);
    }

    // 工程被整体替换（新建/载入示例）时由 app 层调用：丢弃未提交事务与拖拽状态。
    // 否则旧工程的快照会和新工程的布局比 diff，撤销时把旧界面写进新工程（审查 2.1）。
    void cancel_pending_edit();

private:
    // 左栏两种编辑入口：元素几何/样式 与 屏幕条目数据。
    enum class EditMode { Elements, Screens, Filter };

    // 左栏：元素列表 + 恢复全部默认（元素模式）
    void draw_element_list(core::AppContext& context);
    // 左栏：五个默认屏幕的列表（屏幕模式）
    void draw_screen_list(core::AppContext& context);
    // 中栏：16:9 舞台预览 + 拖动/缩放交互
    void draw_stage(core::AppContext& context);
    // 右栏：选中元素的属性表单（元素模式）
    void draw_properties(core::AppContext& context);
    // 右栏：选中屏幕的属性表单（屏幕模式）
    void draw_screen_properties(core::AppContext& context);
    // 左栏：滤镜控件（滤镜模式）——暗角/色偏/模糊/景深 可视化调
    void draw_filter_controls(core::AppContext& context);
    // 两种模式共用：底部校验问题列表。validate() 本身在 ui_layout 里，这里只负责显示。
    void draw_validation();

    // 底部状态行提示（锁定、越界等），带超时，避免一直挂着旧消息
    void set_notice(const char* text);

    // ---- 编辑事务：一次交互 = 一条可撤销命令（状态机在 core，可单测）----
    // snapshot 传 nullptr 表示"用当前值作为起点"（拖动类操作在写入前调用）；
    // 属性面板传 frame_before，因为控件会先改值、后收尾。
    void begin_edit(core::UiEditSession::Kind kind, const std::string& element_id,
                    const std::string& key, const gal::ui::UiLayout* snapshot = nullptr,
                    const std::string& display_label = {});
    void commit_edit(core::AppContext& context);
    // 一次性操作（重置元素 / 恢复默认）：先取快照、改完立即提交。
    void record_change(core::AppContext& context, gal::ui::UiLayout before,
                       const std::string& label);

    std::string element_label(const std::string& id) const;

    gal::ir::Project* project_ = nullptr;

    // 九宫格贴图预览用的纹理查询（与运行时同一份回调管线，见 set_texture_lookup）。
    game::TextureLookup texture_lookup_;

    // 滤镜设置回调（由 app 注入到舞台的 set_filter_settings）+ 面板本地副本。
    // 「滤镜」模式下拖滑杆改 filter_，再经 filter_set_ 写进舞台 → 预览实时反映。
    std::function<void(const gal::ui::ScreenFilterSettings&)> filter_set_;
    gal::ui::ScreenFilterSettings filter_{};

    // BGM 交叉淡出时长回调（由 app 注入到 AudioBus::set_bgm_crossfade_ms）+ 面板本地副本。
    // 「滤镜」模式（演出可调区）拖滑杆改 bgm_crossfade_ms_，再经 bgm_crossfade_set_ 写进 AudioBus。
    std::function<void(float)> bgm_crossfade_set_;
    float bgm_crossfade_ms_ = gal::game::kDefaultBgmCrossfadeMs;

    int selected_ = -1; // 指向 elements 的下标；-1 表示未选中
    // 首次打开自动选中第一个元素只做一次；之后允许用空白处点击真正取消选中
    // （旧实现每帧把 -1 纠正为 0，选中态永远退不回去）。
    bool auto_select_done_ = false;
    EditMode mode_ = EditMode::Elements;
    // 指向 kScreenIds（cpp 内的五个默认屏幕 id 表）；屏幕模式下的选中项。
    int selected_screen_ = 0;
    // 本地面板状态：只用于"有未保存改动"标记，不进 IR。
    // 已知限制：Ctrl+S 会无条件清标记，保存失败（磁盘只读等）也照清，无法区分"已保存"与"存了但失败"。
    bool dirty_ = false;

    // ---- 拖动状态（纯 UI 状态，不缓存元素数据，只记起点） ----
    int drag_ = -1;
    bool drag_resize_ = false;
    bool drag_locked_ = false;
    float drag_press_x_ = 0.0f;
    float drag_press_y_ = 0.0f;
    // 按下瞬间解算出的「可视矩形」（选项组是三个按钮的并集），拖动/缩放全程以它为基准，
    // 不在帧间累加位移，避免漂移；位移过大时也只是整体平移，不会跳。
    gal::ui::PixelRect drag_start_{};

    // 事务状态机（begin/commit 的判定逻辑在 UiEditSession，不依赖 ImGui）
    core::UiEditSession edit_;
    // 每次属性交互递增，拼进 merge_key：保证"先改字号、再改颜色"是两条历史，
    // 而不是被 CommandBus 按同 key 合并成一条（那样一次 Ctrl+Z 会回滚两个改动）。
    unsigned int edit_serial_ = 0;

    std::string notice_;
    double notice_until_ = 0.0;
};

} // namespace gal::editor::ui_imgui
