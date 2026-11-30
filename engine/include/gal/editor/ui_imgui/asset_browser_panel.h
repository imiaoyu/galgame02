#pragma once

// ---------------------------------------------------------------------------
// 资源浏览器面板：工程资源表（Project::resources）的可视化与快速应用。
//
// 计划里 PanelId::ResourceBrowser 一直存在，但此前被节点图"借用"了 id，
// 面板本身并不存在——用户看不到引擎认得哪些资源、也不知道路径是否有效。
// 这里补上：搜索 / 类型过滤 / 缺失标记 / 双击应用到选中节点。
//
// 导入（创作第一步）：顶部「导入资源…」按钮弹原生多选文件对话框（SDL3），
// 选中文件复制到工程 assets/ 下的类型子目录，再经 AddResourceCommand 追加进
// 资源表（可撤销）。文件对话框复用 editor_app 的「异步回调 + atomic 标志 +
// 每帧 poll」模式，但作为独立小封装放在本面板内，不改动 editor_app.cpp。
// ---------------------------------------------------------------------------

#include "gal/editor/core/app_context.h"
#include "gal/editor/core/resource_commands.h"
#include "gal/editor/panel/panel.h"
#include "gal/game/resource_manager.h"
#include "gal/ir/ir_document.h"

#include <SDL3/SDL.h>

#include <atomic>
#include <string>
#include <string_view>
#include <vector>

namespace gal::editor::ui_imgui {

class AssetBrowserPanel : public panel::Panel {
public:
    AssetBrowserPanel(gal::ir::Project* project, const game::ResourceManager* resources);

    panel::PanelId id() const override { return panel::PanelId::AssetBrowser; }
    std::string_view title() const override { return "资源"; }

    void draw(core::AppContext& context) override;

    // 设置资源根目录（工程所在目录的 assets/）。切换工程后由宿主同步，
    // 保证导入落点、运行时 ResourceManager、缺失检测用的是同一个根。
    void set_asset_root(const std::string& root);

private:
    bool matches_filter(const gal::ir::Resource& resource) const;
    // 把资源应用到选中节点：图片 -> Background，音频 -> Audio(play)。
    void apply_to_selected(core::AppContext& context, const gal::ir::Resource& resource) const;

    // ---- 导入：文件对话框（SDL3）与磁盘复制 ----
    // 弹出多选文件对话框。回调可能在另一线程触发，只把结果原子搬回，主循环里消费。
    void open_import_dialog();
    // 每帧轮询：对话框已就绪就取出路径并逐个导入（复制 + 发命令）。
    void poll_import_dialog(core::AppContext& context);
    // 把单个源文件导入工程：复制到 assets/<type>/，返回生成的相对路径（失败返回空串）。
    std::string import_copy_to_assets(const std::string& source_path,
                                      const std::string& type,
                                      std::string* error) const;

    gal::ir::Project* project_ = nullptr;
    const game::ResourceManager* resources_ = nullptr;

    std::string search_;
    int filter_ = 0; // 0 全部 / 1 图片 / 2 音频
    bool missing_only_ = false;

    // 资源根目录（带尾分隔符）：由宿主按当前工程路径同步，见 set_asset_root。
    std::string asset_root_ = "assets/";

    // 导入状态条：非空时在面板底部提示最近一次导入结果（成功数量 / 失败原因）。
    std::string import_status_;
    bool import_status_error_ = false;

    // ---- SDL3 文件对话框的小封装（多选）----
    // 与 editor_app 的单选版同构：atomic ready 标志做跨线程同步，
    // 路径列表由回调线程填充、主线程在 ready 置位后才读取（release/acquire 保证可见性）。
    struct ImportDialogResult {
        static constexpr int kFilterCount = 2;
        std::atomic<bool> ready{false};
        std::vector<std::string> paths;
    };
    static void SDLCALL import_dialog_callback(void* userdata,
                                               const char* const* filelist, int filter);
    ImportDialogResult import_dialog_;
};

} // namespace gal::editor::ui_imgui