#pragma once

// ---------------------------------------------------------------------------
// 校验面板（计划 B9 的展示侧）。
//
// 引擎能加载一个工程，不代表它跑得通：跳转写错一个字母、资源文件被删、
// 选项没配目标节点，运行时只会静默"停住"或降级成占位色块。
// 这里把 ir::validate_project 的结果列出来，点一条就跳到出问题的节点。
// ---------------------------------------------------------------------------

#include "gal/editor/core/app_context.h"
#include "gal/editor/panel/panel.h"
#include "gal/ir/ir_document.h"
#include "gal/ir/validation.h"

#include <functional>
#include <string>
#include <string_view>

namespace gal::editor::ui_imgui {

class ValidationPanel : public panel::Panel {
public:
    explicit ValidationPanel(gal::ir::Project* project);

    panel::PanelId id() const override { return panel::PanelId::Validation; }
    std::string_view title() const override { return "校验"; }

    void draw(core::AppContext& context) override;

    // 点击问题行时定位到场景/节点（由 app 层接线：切场景 + 选中节点 + 聚焦节点图）。
    void set_locate_callback(std::function<void(const std::string&, const std::string&)> callback) {
        locate_ = std::move(callback);
    }

    // 立即重跑一次（保存前、手动点"重新校验"）。
    void refresh();
    const gal::ir::ValidationReport& report() const { return report_; }

    // 资源存在性检查的 assets 根目录。由 app 层在 sync_asset_root() 时注入
    // （跟随工程保存目录，含 walkup 回溯），与 AssetBrowser / ResourceManager 同源。
    // 不设置时 refresh() 回退到相对 "assets/"，保持既有行为。
    void set_asset_root(const std::string& root) { asset_root_ = root; }

private:
    gal::ir::Project* project_ = nullptr;
    gal::ir::ValidationReport report_;
    std::function<void(const std::string&, const std::string&)> locate_;
    std::string asset_root_;

    double last_refresh_time_ = -1000.0;
    bool errors_only_ = false;
};

} // namespace gal::editor::ui_imgui
