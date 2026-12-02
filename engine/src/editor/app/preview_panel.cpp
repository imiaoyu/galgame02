#include "gal/editor/app/preview_panel.h"

#include "gal/editor/core/scene_ops.h"
#include "gal/ui/theme.h"           // Theme::parse_color：解析角色 color 字符串
#include "gal/util/color_util.h"    // theme_to_imcol32：角色色 -> IM_COL32

#include "imgui.h"

#include <algorithm>

namespace gal::editor::app {

PreviewPanel::PreviewPanel(ir::Project* project, game::ResourceManager* resources,
                           game::TextureManager* textures)
    : project_(project), resources_(resources), textures_(textures) {
    // 纹理回调与游戏模式完全一致：查不到就回退占位色块，不做二次实现。
    stage_.set_texture_lookup([this](const std::string& resource_id) -> game::StageTexture {
        if (resources_ == nullptr || textures_ == nullptr) return {};
        const std::string path = resources_->resolve(resource_id);
        if (path.empty()) return {};
        const game::TextureInfo* info = textures_->load(path);
        if (info == nullptr || !info->valid()) return {};
        return game::StageTexture{info->gl_texture, info->width, info->height};
    });
    // 说话人着色与游戏模式一致：按 speaker 查角色表取 color，预览即实机。
    stage_.set_speaker_color_lookup([this](const std::string& speaker) -> ImU32 {
        if (project_ == nullptr) return 0;
        const ir::Character* ch = ir::find_character_by_name(*project_, speaker);
        if (ch == nullptr || ch->color.empty()) return 0;
        bool ok = false;
        const std::uint32_t rgba = gal::ui::Theme::parse_color(ch->color, &ok);
        if (!ok) return 0;
        return gal::util::theme_to_imcol32(rgba);
    });
    stage_.set_chars_per_second(160.0f); // 预览打字比游玩快，避免等逐字
    // 与游戏模式共用同一份界面布局，避免"预览好看、实机跑偏"。
    if (project_ != nullptr) stage_.set_ui_layout(&project_->ui);
}

void PreviewPanel::rebuild(const ir::Scene& scene, const ir::Node& node) {
    runner_ = std::make_unique<game::StoryRunner>(*project_);
    // 从节点第一条指令恢复并跑到第一个停点（Say / Choice / 结束）。
    if (!runner_->restore(scene.id, node.id, 0, project_->initial_variables)) {
        runner_.reset();
        stage_.set_state(nullptr);
        return;
    }
    stage_.set_state(&runner_->state());
}

void PreviewPanel::draw(core::AppContext& context) {
    if (project_ == nullptr) {
        ImGui::TextDisabled("未载入工程");
        return;
    }

    // 工程被替换（载入示例/新建）时，旧 runner 里的 Node* 已经悬空。
    // 先丢弃，再走下面的正常重建逻辑。
    if (context.project_generation != last_generation_) {
        runner_.reset();
        stage_.set_state(nullptr);
        last_entity_ = 0;
        last_scene_id_.clear();
        last_generation_ = context.project_generation;
    }

    const ir::Scene* scene = core::active_scene(*project_, context);
    const ir::Node* node = core::selected_node(*project_, context);
    if (scene == nullptr || node == nullptr) {
        if (runner_ != nullptr) {
            runner_.reset();
            stage_.set_state(nullptr);
            last_entity_ = 0;
            last_scene_id_.clear();
        }
        ImGui::TextDisabled("在节点图中选中一个节点，这里显示它的实际演出");
        return;
    }

    const core::EntityId entity = context.selection.active();
    if (runner_ == nullptr || entity != last_entity_ || scene->id != last_scene_id_) {
        rebuild(*scene, *node);
        last_entity_ = entity;
        last_scene_id_ = scene->id;
    }

    if (runner_ != nullptr) {
        ImGui::TextDisabled("预览 · %s（只读，不影响游戏进度）",
                            runner_->node_title().c_str());
    }

    stage_.set_theme(&context.theme);
    // 逐字机/淡入淡出都靠 dt 推进；预览无需精确帧率，夹一下避免切窗口后跳变。
    stage_.update(std::min(ImGui::GetIO().DeltaTime, 0.1f));
    stage_.draw();
}

} // namespace gal::editor::app
