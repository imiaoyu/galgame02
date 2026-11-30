#pragma once

// ---------------------------------------------------------------------------
// 舞台预览面板（编辑模式的实时演出预览）。
//
// 此前编辑器里只有"节点图 + 指令列表"，看不到这一节点在玩家眼里长什么样，
// 必须 F5 从头跑一遍。这里用同一个 RuntimeStage 渲染选中节点：
// 选中节点 -> StoryRunner 从该节点恢复并跑到第一个停点 -> 舞台画出来。
// 与游戏模式共用渲染代码，预览即所得（WYSIWYG 的最小可用版本）。
//
// 只读：预览用独立的 StoryRunner，不影响游戏模式进度与存档。
// ---------------------------------------------------------------------------

#include "gal/editor/core/app_context.h"
#include "gal/editor/panel/panel.h"
#include "gal/game/resource_manager.h"
#include "gal/game/runtime_stage.h"
#include "gal/game/story_runner.h"
#include "gal/game/texture_manager.h"
#include "gal/ir/ir_document.h"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace gal::editor::app {

class PreviewPanel : public panel::Panel {
public:
    PreviewPanel(ir::Project* project, game::ResourceManager* resources,
                 game::TextureManager* textures);

    panel::PanelId id() const override { return panel::PanelId::StageCanvas; }
    std::string_view title() const override { return "舞台预览"; }

    void draw(core::AppContext& context) override;

private:
    void rebuild(const ir::Scene& scene, const ir::Node& node);

    ir::Project* project_ = nullptr;
    game::ResourceManager* resources_ = nullptr;
    game::TextureManager* textures_ = nullptr;

    std::unique_ptr<game::StoryRunner> runner_;
    game::RuntimeStage stage_;

    core::EntityId last_entity_ = 0;
    std::string last_scene_id_;
    // StoryRunner 内部持有 const ir::Node*；工程一旦被整体替换，旧指针立即悬空。
    // 重建 key 只有 entity/scene 时（切工程后恰好相同）不会触发重建，所以用代次兜底。
    std::uint64_t last_generation_ = 0;
};

} // namespace gal::editor::app
