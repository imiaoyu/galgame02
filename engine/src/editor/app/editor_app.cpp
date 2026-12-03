#include "gal/editor/app/editor_app.h"

#include "gal/ui_imgui/sdl_imgui_host.h"

#include "gal/game/save_overlay.h"
#include "gal/game/game_ui.h"
#include "gal/game/window_mode.h"
#include "gal/game/save_runner.h"
#include "gal/editor/core/node_commands.h"
#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/ui_imgui/dialogue_editor_panel.h"
#include "gal/editor/ui_imgui/character_panel.h"
#include "gal/ui_imgui/font_manager.h"
#include "gal/editor/ui_imgui/inspector_panel.h"
#include "gal/editor/ui_imgui/node_graph_panel.h"
#include "gal/editor/ui_imgui/widgets.h"
#include "gal/editor/ui_imgui/widgets_asset.h"
#include "gal/ir/references.h"
#include "gal/ir/validation.h"
#include "gal/util/action_meta.h"
#include "gal/util/color_util.h"
#include "gal/util/path_util.h"
#include "min_png.h"                 // png::write_png：编辑器截图冒烟把 GL framebuffer 存 PNG
#include "gal/util/string_util.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"
#include "imgui_stdlib.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#ifdef _WIN32
// 导出向导只做「调脚本 + 打开产物目录」两件与平台相关的事：
//   - _popen 拉起 python 子进程跑 tools/export_player.py（不用第三方库）
//   - ShellExecuteExW 打开 dist/<工程名>（打开文件夹按钮）
#include <windows.h>
#include <shellapi.h>
#include <objbase.h> // CoInitializeEx：ShellExecuteExW 打开文件夹前要初始化 COM
#include <cstdio>
#endif

#include <algorithm>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gal::editor::app {

namespace {

// 新建工程后的起步指引：集中放一处，控制台与状态栏共用同一份文案。
// 四步对应编辑器四个核心面板，作者照着走就能从空白工程推进到可运行。
constexpr char kNewProjectNextSteps[] =
    "工程已创建。下一步：① 资源面板导入背景/立绘 ② 节点图右键新增对白节点 "
    "③ 界面设计调整外观 ④ 工程菜单导出";

// Inspector 的可写句柄：把「字段名」翻译成 IR 里真实存在的成员。
//
// 只持有 project / scene_id / node_id 而不缓存 Node*：节点可能被删除、被撤销、
// 场景可能被切换，指针会失效，而 id 在任何时候都能重新解析出正确节点。
//
// 必须带 scene_id：跨场景撤销时若用"当前激活场景"解析，A 场景的旧值会被写进
// B 场景的同名节点（每个场景的第一个节点都叫 node_01），属于静默数据串场景。
const ir::Action* find_first_say(const ir::Node& node) {
    for (const ir::Action& action : node.actions) {
        if (action.type == ir::ActionType::Say) return &action;
    }
    return nullptr;
}

ir::Action* find_first_say(ir::Node& node) {
    for (ir::Action& action : node.actions) {
        if (action.type == ir::ActionType::Say) return &action;
    }
    return nullptr;
}

class NodeEditable : public core::IEditable {
public:
    NodeEditable(ir::Project* project, std::string scene_id, std::string node_id)
        : project_(project), scene_id_(std::move(scene_id)), node_id_(std::move(node_id)) {}

    std::string type_name() const override { return "DialogueNode"; }

    bool get_field(const std::string& field_name, ir::Value* out) const override {
        if (out == nullptr) return false;
        const ir::Node* node = resolve_node();
        if (node == nullptr) return false;

        if (field_name == "node_id") {
            *out = ir::Value(node->id);
            return true;
        }
        if (field_name == "title") {
            *out = ir::Value(node->title);
            return true;
        }
        if (field_name == "action_count") {
            *out = ir::Value(static_cast<int64_t>(node->actions.size()));
            return true;
        }
        if (field_name == "speaker" || field_name == "text" || field_name == "voice") {
            // 三个对白字段都挂在"第一条 Say"上：节点里没有 Say 时它们没有承载者，
            // 必须报"不存在"，而不是凭空给个空串。
            const ir::Action* say = find_first_say(*node);
            if (say == nullptr) return false;
            if (field_name == "speaker") {
                *out = ir::Value(say->speaker);
            } else if (field_name == "text") {
                *out = ir::Value(say->text);
            } else {
                *out = ir::Value(say->voice);
            }
            return true;
        }
        return false;
    }

    bool set_field(const std::string& field_name, const ir::Value& value) override {
        ir::Node* node = resolve_node();
        if (node == nullptr) return false;

        if (field_name == "title") {
            node->title = value.as_string();
            return true;
        }
        if (field_name == "speaker" || field_name == "text" || field_name == "voice") {
            ir::Action* say = find_first_say(*node);
            if (say == nullptr) return false; // 没有 Say 可写，交给调用方置灰/失败
            if (field_name == "speaker") {
                say->speaker = value.as_string();
            } else if (field_name == "text") {
                say->text = value.as_string();
            } else {
                say->voice = value.as_string();
            }
            return true;
        }
        // node_id / action_count 只读，未知字段同样拒绝写入。
        return false;
    }

    const std::string& node_id() const { return node_id_; }

private:
    // 每次读写都重新解析：撤销/删除会重建 nodes，缓存的 Node* 会悬空。
    // 用构造时记录的 scene_id，而不是当前激活场景——否则跨场景撤销会写错节点。
    ir::Node* resolve_node() const {
        if (project_ == nullptr) return nullptr;
        ir::Scene* scene = project_->find_scene(scene_id_);
        return scene == nullptr ? nullptr : scene->find_node(node_id_);
    }

    ir::Project* project_ = nullptr;
    std::string scene_id_;
    std::string node_id_;
};

} // namespace

// 把 IR 节点里的 Say Action 暴露给 Inspector：视图 + 可写句柄，
// 真正的剧情编辑由 DialogueEditorPanel 直接写回 IR，避免两个真相源。
class IrNodeProvider : public ui_imgui::ComponentViewProvider {
public:
    IrNodeProvider(ir::Project* project, core::AppContext* context)
        : project_(project), context_(context) {}

    std::vector<ui::ComponentView> views_for(const std::vector<core::EntityId>& ids) override {
        std::vector<ui::ComponentView> views;
        if (project_ == nullptr || context_ == nullptr) return views;
        const ir::Scene* scene = core::active_scene(*project_, *context_);
        if (scene == nullptr) return views;

        for (core::EntityId id : ids) {
            std::size_t index = 0;
            if (!core::entity_to_node_index(id, &index)) continue;
            if (index >= scene->nodes.size()) continue;
            const ir::Node& node = scene->nodes[index];

            // 与可写句柄共用同一个"第一条 Say"定义，避免两处判定漂移。
            const ir::Action* say = find_first_say(node);

            ui::ComponentView view;
            view.type_name = "DialogueNode";
            view.fields["node_id"] = ir::Value(node.id);
            view.fields["title"] = ir::Value(node.title);
            view.fields["action_count"] = ir::Value(static_cast<int64_t>(node.actions.size()));
            if (say != nullptr) {
                view.fields["speaker"] = ir::Value(say->speaker);
                view.fields["text"] = ir::Value(say->text);
                view.fields["voice"] = ir::Value(say->voice);
            }
            views.push_back(std::move(view));
        }
        return views;
    }

    core::IEditable* editable_for(core::EntityId id) override {
        if (project_ == nullptr || context_ == nullptr) return nullptr;
        std::size_t index = 0;
        if (!core::entity_to_node_index(id, &index)) return nullptr;
        const ir::Scene* scene = core::active_scene(*project_, *context_);
        if (scene == nullptr || index >= scene->nodes.size()) return nullptr;

        // 句柄要跨帧存活（SetFieldCommand 历史里存的是裸指针），因此：
        //   - 键用 scene_id/node_id 而不是 EntityId（下标会被复用，指向别的节点）；
        //   - 对象只增不删：节点/场景被删时 resolve_node() 自然返回 nullptr，
        //     命令按既有逻辑安全失败。若在这里 replace 销毁，历史里的指针立刻悬空。
        const std::string key = scene->id + "/" + scene->nodes[index].id;
        std::unique_ptr<NodeEditable>& slot = editables_[key];
        if (slot == nullptr) {
            slot = std::make_unique<NodeEditable>(project_, scene->id, scene->nodes[index].id);
        }
        return slot.get();
    }

private:
    ir::Project* project_ = nullptr;
    core::AppContext* context_ = nullptr;
    // 键 = scene_id + "/" + node_id。只增不删，见 editable_for 的注释。
    std::map<std::string, std::unique_ptr<NodeEditable>> editables_;
};

class ConsolePanel : public panel::Panel {
public:
    panel::PanelId id() const override { return panel::PanelId::Console; }
    std::string_view title() const override { return "控制台"; }

    void draw(core::AppContext& context) override {
        if (ImGui::Button("清空")) lines_.clear();
        ImGui::SameLine();
        ImGui::TextDisabled("%zu 行", lines_.size());
        ImGui::Separator();

        ImGui::BeginChild("##console_body", ImVec2(0.0f, 0.0f), false,
                          ImGuiWindowFlags_HorizontalScrollbar);
        const ImVec4 color = gal::util::theme_to_imvec4(
            context.theme.color(gal::ui::ThemeColor::TextSecondary));
        for (const std::string& line : lines_) {
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextUnformatted(line.c_str());
            ImGui::PopStyleColor();
        }
        if (scroll_to_bottom_) {
            ImGui::SetScrollHereY(1.0f);
            scroll_to_bottom_ = false;
        }
        if (lines_.empty()) ImGui::TextDisabled("暂无输出");
        ImGui::EndChild();
    }

    void log(const std::string& line) {
        lines_.push_back(line);
        scroll_to_bottom_ = true;
        // 控制台是运行日志，不是数据源：限制长度防止长时间运行后无限增长。
        if (lines_.size() > 500) lines_.erase(lines_.begin(), lines_.begin() + 100);
    }

private:
    std::vector<std::string> lines_;
    bool scroll_to_bottom_ = false;
};

namespace {

// 工程树：场景 -> 节点 两级。IR 支持多场景，UI 必须能看见并切换，
// 否则节点图/剧情编辑只能编辑入口场景（此前正是如此）。
class ProjectTreePanel : public panel::Panel {
public:
    ProjectTreePanel(EditorApp& app, ir::Project& project) : app_(app), project_(project) {}

    panel::PanelId id() const override { return panel::PanelId::ProjectTree; }
    std::string_view title() const override { return "工程"; }

    void draw(core::AppContext& context) override {
        ui_imgui::Ui ui(context.theme);

        ImGui::TextUnformatted(project_.name.c_str());
        std::size_t node_total = 0;
        for (const ir::Scene& scene : project_.scenes) node_total += scene.nodes.size();
        ImGui::TextDisabled("%zu 场景 · %zu 节点", project_.scenes.size(), node_total);

        ImGui::SetNextItemWidth(-1.0f);
        ImGui::InputTextWithHint("##tree_search", "搜索节点标题或 id…", &search_);

        const std::string active = context.active_scene;
        for (ir::Scene& scene : project_.scenes) {
            ImGui::PushID(scene.id.c_str());
            if (!search_.empty()) ImGui::SetNextItemOpen(true, ImGuiCond_Always);

            ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen
                | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
            if (scene.id == active) flags |= ImGuiTreeNodeFlags_Selected;

            const bool entry = (scene.id == project_.entry_scene);
            const std::string label = (entry ? "★ " : "") + (scene.title.empty() ? scene.id : scene.title);
            const bool open = ImGui::TreeNodeEx("##scene", flags, "%s", label.c_str());

            if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen()) app_.switch_scene(scene.id);

            if (ImGui::BeginPopupContextItem("##scene_ctx")) {
                if (ImGui::MenuItem("设为入口场景")) app_.set_entry_scene(scene.id);
                // 场景的增删会重建 vector，必须等遍历结束再执行，否则迭代器失效。
                if (ImGui::MenuItem("新建场景")) queue(PendingOp::NewScene, scene.id, 0);
                ImGui::Separator();
                ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.42f, 0.42f, 1.0f));
                if (ImGui::MenuItem("删除此场景")) queue(PendingOp::DeleteScene, scene.id, 0);
                ImGui::PopStyleColor();
                ImGui::EndPopup();
            }

            if (open) {
                for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
                    ir::Node& node = scene.nodes[i];
                    const std::string text = node.title + "  " + node.id;
                    if (!search_.empty()
                        && !gal::util::contains_case_insensitive(node.title, search_)
                        && !gal::util::contains_case_insensitive(node.id, search_)) {
                        continue;
                    }

                    const bool selected = scene.id == active
                        && context.selection.contains(core::node_entity(i));
                    ImGui::PushID(node.id.c_str());
                    if (ImGui::Selectable(text.c_str(), selected,
                                          ImGuiSelectableFlags_AllowDoubleClick)) {
                        app_.switch_scene(scene.id);
                        context.selection.set_single(core::node_entity(i));
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                            app_.focus_node(scene.id, node.id);
                        }
                    }
                    // 左栏较窄，"标题 + id" 单行超出列宽时 Dear ImGui 会硬截断 id，
                    // 作者对照 JSON 时读不出完整 id。悬停给一条 tooltip 显示全量 id，
                    // 行内照旧截断显示，不再是无提示地丢字。
                    ImGui::SetItemTooltip("节点 id: %s", node.id.c_str());
                    if (ImGui::BeginPopupContextItem("##node_ctx")) {
                        // 节点的增删同样会重建 nodes，统一延迟到遍历结束后执行。
                        if (ImGui::MenuItem("从此节点开始运行")) {
                            queue(PendingOp::RunNode, scene.id, i);
                        }
                        if (ImGui::MenuItem("复制节点")) queue(PendingOp::DuplicateNode, scene.id, i);
                        ImGui::Separator();
                        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.42f, 0.42f, 1.0f));
                        if (ImGui::MenuItem("删除节点")) queue(PendingOp::DeleteNode, scene.id, i);
                        ImGui::PopStyleColor();
                        ImGui::EndPopup();
                    }
                    ImGui::PopID();
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }

        ui.separator();
        if (ImGui::Button("+ 新建场景")) queue(PendingOp::NewScene, {}, 0);

        // 当前场景属性：标题与入口节点——这两个字段改错的代价比改错对白高得多。
        ir::Scene* scene = core::active_scene(project_, context);
        if (scene != nullptr) {
            ui.separator();
            ImGui::TextDisabled("当前场景");
            ImGui::SetNextItemWidth(-1.0f);
            // 场景标题走命令（失焦提交）：InputText 直接绑临时缓冲，失活且值变了
            // 才派发一条 SetSceneTitleCommand，避免每帧刷撤销历史。Ctrl+Z 可撤销。
            char title_buf[128];
            std::snprintf(title_buf, sizeof(title_buf), "%s", scene->title.c_str());
            ImGui::InputText("##scene_title", title_buf, sizeof(title_buf));
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                const std::string new_title(title_buf);
                if (new_title != scene->title) {
                    context.commands.dispatch(
                        std::make_unique<core::SetSceneTitleCommand>(scene, new_title));
                }
            }

            std::string entry_label = "（未设置入口节点）";
            for (const ir::Node& node : scene->nodes) {
                if (node.id == scene->entry_node) {
                    entry_label = node.title + " (" + node.id + ")";
                    break;
                }
            }
            ImGui::SetNextItemWidth(-1.0f);
            if (ImGui::BeginCombo("##entry_node", entry_label.c_str())) {
                for (const ir::Node& node : scene->nodes) {
                    const bool selected = node.id == scene->entry_node;
                    const std::string label = node.title + "##" + node.id;
                    if (ImGui::Selectable(label.c_str(), selected)) {
                        // 与剧情编辑器同一套路：入口改动走命令，Ctrl+Z 可撤销。
                        context.commands.dispatch(
                            std::make_unique<core::SetSceneEntryCommand>(scene, node.id));
                    }
                }
                ImGui::EndCombo();
            }
        }

        flush_pending(context);
    }

private:
    enum class PendingOp { None, NewScene, DeleteScene, DeleteNode, DuplicateNode, RunNode };

    void queue(PendingOp op, std::string scene_id, std::size_t node_index) {
        pending_ = op;
        pending_scene_ = std::move(scene_id);
        pending_node_ = node_index;
    }

    void flush_pending(core::AppContext& context) {
        const PendingOp op = pending_;
        pending_ = PendingOp::None;
        if (op == PendingOp::None) return;

        if (op == PendingOp::NewScene) {
            app_.create_scene();
            return;
        }
        if (op == PendingOp::DeleteScene) {
            app_.delete_scene(pending_scene_);
            return;
        }

        // 节点级操作先切场景并选中目标节点，复用 app 层的统一实现。
        app_.switch_scene(pending_scene_);
        context.selection.set_single(core::node_entity(pending_node_));
        switch (op) {
            case PendingOp::DeleteNode: app_.delete_selected_node(); break;
            case PendingOp::DuplicateNode: app_.duplicate_selected_node(); break;
            case PendingOp::RunNode: {
                const ir::Scene* scene = project_.find_scene(pending_scene_);
                if (scene != nullptr && pending_node_ < scene->nodes.size()) {
                    app_.run_from_node(scene->id, scene->nodes[pending_node_].id);
                }
                break;
            }
            default: break;
        }
    }

    EditorApp& app_;
    ir::Project& project_;
    std::string search_;

    PendingOp pending_ = PendingOp::None;
    std::string pending_scene_;
    std::size_t pending_node_ = 0;
};

} // namespace

EditorApp::EditorApp()
    : dock_(panels_), project_(ir::make_sample_project()),
      saves_("saves/") {
    context_.theme = gal::ui::Theme::builtin_dark();
    theme_.set_theme(context_.theme);
}

// ---------------------------------------------------------------------------
// 工程文件：打开 / 另存为 / 最近打开
// ---------------------------------------------------------------------------

// 文件对话框回调：可能在另一个线程触发，这里只把选中的路径原子地搬回主线程，
// 绝不能在这里碰 project_ / 面板 / runner（它们都持有 project_ 的引用或裸指针）。
// filelist 语义见 SDL_dialog.h：NULL=出错，指向 NULL=用户取消，否则是 nullptr 结尾的路径数组。
void SDLCALL EditorApp::dialog_callback(void* userdata, const char* const* filelist, int /*filter*/) {
    auto* result = static_cast<PendingDialogResult*>(userdata);
    if (filelist == nullptr || filelist[0] == nullptr) return; // 取消或出错：不置标志，主线程自然忽略
    std::size_t i = 0;
    for (; i + 1 < kDialogPathCap && filelist[0][i] != '\0'; ++i) result->path[i] = filelist[0][i];
    result->path[i] = '\0';
    result->ready.store(true, std::memory_order_release);
}

void EditorApp::poll_pending_dialog() {
    if (!dialog_result_.ready.load(std::memory_order_acquire)) return;
    // 先摘下标志再处理：处理途中若再触发同名对话框不会重入
    dialog_result_.ready.store(false, std::memory_order_release);
    std::string path(dialog_result_.path);
    const PendingDialogKind kind = pending_dialog_kind_;
    pending_dialog_kind_ = PendingDialogKind::None;
    if (path.empty()) return;

    if (kind == PendingDialogKind::Open) {
        std::string opening = path;
        request_project_switch([this, opening]() { load_project_from_disk(opening); },
                               "打开工程");
        return;
    }
    if (kind == PendingDialogKind::SaveAs) {
        // 另存为没写扩展名时补上 .gal.json，避免存出一个无扩展名文件
        const std::string ext = ".gal.json";
        if (path.size() < ext.size() || path.compare(path.size() - ext.size(), ext.size(), ext) != 0) {
            path += ext;
        }
        do_save_project_to(path);
        return;
    }
}

bool EditorApp::load_project_from_disk(const std::string& path) {
    ir::Project loaded;
    std::string error;
    if (!ir::project_load(path, &loaded, &error)) {
        status_message_ = "打开失败: " + error;
        log_console(status_message_ + "（" + path + "）");
        return false;
    }
    // 加载成功才替换：project_load 失败时不会动 project_，旧工程保持可用
    project_ = std::move(loaded);
    // 复用既有清理流程：清命令历史 + 重置选区 + 推进 project_generation + 注册资源 +
    // 退出游戏模式 + 取消未提交的界面事务。漏掉会让撤销写到旧工程的悬空指针。
    reset_after_project_change();
    project_path_ = path;
    sync_asset_root(); // assets 根跟随新工程目录（运行时解析 + 面板导入落点同步）
    push_recent_path(path);
    status_message_ = "已打开工程: " + path;
    log_console(status_message_);
    return true;
}

void EditorApp::do_save_project_to(const std::string& path) {
    const std::size_t errors = validate_and_log();
    std::string error;
    if (ir::project_save(project_, path, &error)) {
        project_path_ = path; // 另存为成功后，当前工程指向新路径
        // 让工程自包含：把 resources 引用的素材复制进新工程 assets/。必须在
        // sync_asset_root 之前调用——那时 src_root 仍能定位到原 assets（源码树/旧目录），
        // sync 之后再算 src_root 会指向尚不存在的新工程 assets，就没源可复制了。
        ensure_project_assets_selfcontained(path);
        sync_asset_root();   // assets 根跟随新保存目录
        push_recent_path(path);
        // 落盘成功即清除「未保存改动」标记：导出向导据此判断要不要先提示保存
        saved_edit_generation_ = edit_generation_;
        status_message_ = errors > 0
            ? "已保存，但有 " + std::to_string(errors) + " 个校验错误: " + path
            : "工程已保存: " + path;
    } else {
        status_message_ = "保存失败: " + error;
    }
    log_console(status_message_);
}

// 让工程「自包含」：把 project.resources 引用的素材文件，从当前 assets 根复制到
// 新工程目录下的 assets/。解决「非程序员把模板工程另存到别处/发给别人后，因为那边
// 没有 assets/，背景立绘全退化成占位色块」——保存即把依赖素材带进工程目录。
//
// 源 assets 根：复用 sync_asset_root 的两层定位（已保存目录的 assets/ 优先，否则从
// exe 目录向上回溯源码树 assets/）。目标：新工程目录下的 assets/。
// 容错：单文件缺失/复制失败只记日志，绝不阻断保存（工程 JSON 已落盘）。
// 不覆盖：目标已存在同名文件时跳过（copy_if_different 语义），保护作者改过的素材。
void EditorApp::ensure_project_assets_selfcontained(const std::string& path) {
    // 源 assets 根：与 sync_asset_root 同一套两层定位。
    std::string src_root = gal::util::asset_root_for_project(project_path_);
    if (!gal::util::file_exists_utf8(src_root)) {
        if (const char* base = SDL_GetBasePath()) {
            const std::string walkup = gal::util::find_assets_root_walkup(base);
            if (!walkup.empty()) src_root = walkup;
        }
    }
    // 目标 assets 根：新工程目录下的 assets/（尚未创建时 copy_referenced_assets 负责建）。
    const std::string dst_root = gal::util::asset_root_for_project(path);

    // 收集 resources 引用的相对路径，交给纯函数复制（逻辑在 path_util，可单测）。
    std::vector<std::string> rel_paths;
    rel_paths.reserve(project_.resources.size());
    for (const auto& resource : project_.resources) rel_paths.push_back(resource.path);

    const auto stats = gal::util::copy_referenced_assets(src_root, dst_root, rel_paths);
    if (stats.copied > 0 || stats.failed > 0) {
        log_console("已把 " + std::to_string(stats.copied) + " 个素材复制进工程 assets/" +
                    (stats.failed > 0 ? "（" + std::to_string(stats.failed) +
                                       " 个失败，详见日志）" : ""));
    }
}

// 取当前工程所在目录，作为对话框的起始位置；没有当前路径时返回空串交由系统决定
static std::string dialog_default_dir(const std::string& project_path) {
    const std::size_t slash = project_path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : project_path.substr(0, slash);
}

void EditorApp::open_project_dialog() {
    static constexpr SDL_DialogFileFilter kFilters[] = {
        {"Galgame 工程 (*.gal.json)", "gal.json"},
        {"全部文件 (*)", "*"},
    };
    pending_dialog_kind_ = PendingDialogKind::Open;
    SDL_ShowOpenFileDialog(&EditorApp::dialog_callback, &dialog_result_, host_.window(),
                           kFilters, static_cast<int>(std::size(kFilters)),
                           dialog_default_dir(project_path_).c_str(), false);
}

void EditorApp::save_project_as_dialog() {
    static constexpr SDL_DialogFileFilter kFilters[] = {
        {"Galgame 工程 (*.gal.json)", "gal.json"},
    };
    pending_dialog_kind_ = PendingDialogKind::SaveAs;
    SDL_ShowSaveFileDialog(&EditorApp::dialog_callback, &dialog_result_, host_.window(),
                           kFilters, static_cast<int>(std::size(kFilters)),
                           dialog_default_dir(project_path_).c_str());
}

void EditorApp::push_recent_path(const std::string& path) {
    if (path.empty()) return;
    // 去重：先把同名项拿掉，再把最新路径顶到最前，最后截断到 8 条
    recent_paths_.erase(
        std::remove(recent_paths_.begin(), recent_paths_.end(), path), recent_paths_.end());
    recent_paths_.insert(recent_paths_.begin(), path);
    if (recent_paths_.size() > 8) recent_paths_.resize(8);
}

EditorApp::~EditorApp() {
    shutdown();
}

void EditorApp::register_default_panels() {
    panels_.add(std::make_unique<ProjectTreePanel>(*this, project_),
                panel::DockArea{panel::PanelId::ProjectTree, panel::DockSlot::Left, 0.20f});

    auto browser = std::make_unique<ui_imgui::AssetBrowserPanel>(&project_, &resources_);
    asset_browser_ = browser.get();
    panels_.add(std::move(browser),
                panel::DockArea{panel::PanelId::AssetBrowser, panel::DockSlot::Left, 0.20f});

    auto graph = std::make_unique<ui_imgui::NodeGraphPanel>(&project_);
    node_graph_ = graph.get(); // 所有权交给 panels_，此处仅缓存裸指针
    graph->set_run_from_node([this](const std::string& scene_id, const std::string& node_id) {
        run_from_node(scene_id, node_id);
    });
    panels_.add(std::move(graph),
                panel::DockArea{panel::PanelId::NodeGraph, panel::DockSlot::Center, 1.0f});

    panels_.add(std::make_unique<PreviewPanel>(&project_, &resources_, &textures_),
                panel::DockArea{panel::PanelId::StageCanvas, panel::DockSlot::Center, 1.0f});

    // 界面设计器与舞台预览同区 tab 并存：改完几何立刻切到预览看整体观感，
    // 两个面板都直接读 project_.ui，不存在"编辑器改的"和"运行时用的"两份数据。
    auto ui_designer = std::make_unique<ui_imgui::UiDesignerPanel>(&project_);
    ui_designer_ = ui_designer.get(); // 所有权交给 panels_，此处仅缓存裸指针
    // 设计器预览九宫格贴图底板要用纹理：复用与舞台预览完全相同的解析管线
    // （资源 id -> 路径 -> TextureManager 解码缓存），保证预览与实机同一张图、同一套切法。
    ui_designer->set_texture_lookup([this](const std::string& resource_id) -> game::StageTexture {
        const std::string path = resources_.resolve(resource_id);
        if (path.empty()) return {};
        const game::TextureInfo* info = textures_.load(path);
        if (info == nullptr || !info->valid()) return {};
        return game::StageTexture{info->gl_texture, info->width, info->height};
    });
    // 设计器「滤镜」模式调滑杆时，经此回调把滤镜设置写进舞台（预览实时生效）。
    ui_designer->set_filter_settings_callback(
        [this](const gal::ui::ScreenFilterSettings& s) { stage_.set_filter_settings(s); });
    // 设计器「滤镜」模式的 BGM 交叉淡出时长滑杆：经此回调把毫秒值写进 AudioBus，
    // 下一次剧情切 BGM 即用新时长（即时生效，无需重启）。
    ui_designer->set_bgm_crossfade_ms_callback(
        [this](float ms) { audio_.set_bgm_crossfade_ms(ms); });
    panels_.add(std::move(ui_designer),
                panel::DockArea{panel::PanelId::UiDesigner, panel::DockSlot::Center, 1.0f});

    // 资源引用字段（Inspector / 剧情编辑 / 角色面板共用）的缩略图管线：
    // resource_id -> 解析路径 -> TextureManager 解码缓存，与舞台预览 / 界面设计器
    // 完全同源，保证"预览、实机、Inspector"三处看到的是同一张图。
    ui_imgui::AssetThumbnailLookup asset_thumb =
        [this](const std::string& resource_id) -> ui_imgui::AssetThumbnail {
            const std::string path = resources_.resolve(resource_id);
            if (path.empty()) return {};
            const game::TextureInfo* info = textures_.load(path);
            if (info == nullptr || !info->valid()) return {};
            return ui_imgui::AssetThumbnail{info->gl_texture, info->width, info->height};
        };

    auto dialogue = std::make_unique<ui_imgui::DialogueEditorPanel>(&project_);
    dialogue->set_thumbnail_lookup(asset_thumb);
    panels_.add(std::move(dialogue),
                panel::DockArea{panel::PanelId::DialogueTable, panel::DockSlot::Right, 0.34f});

    // 角色设定面板：工程角色表的可视化编辑，对白说话人下拉的候选来源。
    // 注册进 registry 后，「视图」菜单会自动出现勾选项（菜单由注册表驱动，见 draw_menu_bar）。
    auto characters = std::make_unique<ui_imgui::CharacterPanel>(&project_);
    characters->set_thumbnail_lookup(asset_thumb);
    panels_.add(std::move(characters),
                panel::DockArea{panel::PanelId::Characters, panel::DockSlot::Left, 0.20f});

    node_provider_ = std::make_unique<IrNodeProvider>(&project_, &context_);
    auto inspector = std::make_unique<ui_imgui::InspectorPanel>(node_provider_.get(), evaluator_);
    inspector->set_resource_context(&project_, asset_thumb);
    panels_.add(std::move(inspector),
                panel::DockArea{panel::PanelId::Inspector, panel::DockSlot::Right, 0.34f});

    // Inspector 与 IR 双向绑定：读靠 views_for，写靠 editable_for 给出的句柄。
    // provider 必须拿非 const 工程指针，否则属性面板只能看不能改。
    auto validation = std::make_unique<ui_imgui::ValidationPanel>(&project_);
    validation_ = validation.get();
    validation->set_locate_callback([this](const std::string& scene_id, const std::string& node_id) {
        focus_node(scene_id, node_id);
    });
    panels_.add(std::move(validation),
                panel::DockArea{panel::PanelId::Validation, panel::DockSlot::Right, 0.34f});

    auto console = std::make_unique<ConsolePanel>();
    console_panel_ = console.get(); // 所有权交给 panels_，此处仅缓存裸指针
    for (const auto& line : pending_logs_) console_panel_->log(line);
    pending_logs_.clear();
    panels_.add(std::move(console),
                panel::DockArea{panel::PanelId::Console, panel::DockSlot::Bottom, 0.22f});
}

void EditorApp::log_console(const std::string& line) {
    if (console_panel_ != nullptr) {
        console_panel_->log(line);
    } else {
        pending_logs_.push_back(line); // 面板尚未创建时缓冲
    }
}

// ---------------------------------------------------------------------------
// 编辑操作
// ---------------------------------------------------------------------------

void EditorApp::switch_scene(const std::string& scene_id) {
    if (scene_id.empty() || context_.active_scene == scene_id) return;
    core::set_active_scene(project_, context_, scene_id);
    status_message_ = "当前场景：" + scene_id;
}

void EditorApp::create_scene() {
    ir::Scene scene;
    scene.id = core::next_scene_id(project_);
    scene.title = "新场景 " + std::to_string(project_.scenes.size() + 1);

    ir::Node first = core::make_node(ir::ActionType::Say, scene, 0.0f, 0.0f);
    scene.entry_node = first.id;
    scene.nodes.push_back(std::move(first));

    project_.scenes.push_back(std::move(scene));

    // 场景被 push_back 后旧的 Scene* 全部失效，历史里的命令必须清掉。
    context_.commands.clear_history();
    context_.active_scene = project_.scenes.back().id;
    context_.selection.set_single(1);
    status_message_ = "已新建场景：" + project_.scenes.back().title;
    log_console(status_message_);
}

void EditorApp::delete_scene(const std::string& scene_id) {
    if (project_.scenes.size() <= 1) {
        status_message_ = "至少保留一个场景";
        log_console(status_message_);
        return;
    }
    auto it = std::find_if(project_.scenes.begin(), project_.scenes.end(),
                           [&](const ir::Scene& scene) { return scene.id == scene_id; });
    if (it == project_.scenes.end()) return;

    project_.scenes.erase(it);
    context_.commands.clear_history();
    if (project_.entry_scene == scene_id && !project_.scenes.empty()) {
        project_.entry_scene = project_.scenes.front().id;
    }
    // 只有删的是当前场景才切走；删别的场景时不应打断正在编辑的场景。
    if (context_.active_scene == scene_id) {
        context_.active_scene = project_.scenes.front().id;
        context_.selection.clear();
        if (!project_.scenes.front().nodes.empty()) context_.selection.set_single(1);
    }
    status_message_ = "已删除场景：" + scene_id;
    log_console(status_message_);
}

void EditorApp::set_entry_scene(const std::string& scene_id) {
    if (project_.find_scene(scene_id) == nullptr) return;
    // 走命令：改工程级入口场景可撤销（与场景入口节点 SetSceneEntryCommand 同套路）。
    // 校验（场景存在）放在命令 execute 里，这里派发前也保留一道快速拦截。
    context_.commands.dispatch(
        std::make_unique<core::SetEntrySceneCommand>(&project_, scene_id));
    status_message_ = "入口场景已设为：" + scene_id;
    log_console(status_message_);
}

void EditorApp::create_node(ir::ActionType type) {
    if (node_graph_ != nullptr) {
        node_graph_->add_node_at_view_center(context_, type);
    } else {
        ir::Scene* scene = core::active_scene(project_, context_);
        if (scene == nullptr) return;
        ir::Node node = core::make_node(type, *scene, 0.0f, 0.0f);
        context_.commands.dispatch(std::make_unique<core::AddNodeCommand>(
            scene, std::move(node), &context_.selection));
    }
    status_message_ = std::string("已新增") + ir::action_meta(type).label_zh + "节点";
}

void EditorApp::delete_selected_node() {
    ir::Scene* scene = core::active_scene(project_, context_);
    if (scene == nullptr || context_.selection.empty()) {
        status_message_ = "未选中节点";
        return;
    }

    // 多选：整批交给 RemoveNodesCommand（一条可撤销历史），避免 app 先删 active、
    // 面板再删剩余项产生两条历史（Ctrl+Z 要撤两次）。单选仍走 RemoveNodeCommand。
    if (context_.selection.size() > 1) {
        std::vector<std::size_t> indices;
        indices.reserve(context_.selection.ids().size());
        for (core::EntityId id : context_.selection.ids()) {
            std::size_t index = 0;
            if (core::entity_to_node_index(id, &index) && index < scene->nodes.size()) {
                indices.push_back(index);
            }
        }
        if (indices.empty()) {
            status_message_ = "选区超出节点范围";
            return;
        }
        const std::size_t count = indices.size();
        // clear_refs=false：与单选删除一致，保留用户数据、悬空引用交校验面板提示且可撤销。
        context_.commands.dispatch(
            std::make_unique<core::RemoveNodesCommand>(scene, std::move(indices),
                                                       &context_.selection, false));
        status_message_ = "已删除 " + std::to_string(count) + " 个节点（Ctrl+Z 可撤销）";
        log_console(status_message_);
        return;
    }

    std::size_t index = 0;
    if (!core::entity_to_node_index(context_.selection.active(), &index)
        || index >= scene->nodes.size()) {
        status_message_ = "选区超出节点范围";
        return;
    }
    const std::string node_id = scene->nodes[index].id;
    const int refs = ir::count_references(*scene, node_id, static_cast<int>(index));
    // 键盘删除不做"清引用"：保留用户数据，悬空引用交给校验面板提示，且可 Ctrl+Z 撤销。
    context_.commands.dispatch(std::make_unique<core::RemoveNodeCommand>(
        scene, index, &context_.selection, false));
    status_message_ = "已删除节点 " + node_id + "（Ctrl+Z 可撤销）";
    if (refs > 0) {
        status_message_ += "，另有 " + std::to_string(refs) + " 处引用已悬空";
    }
    log_console(status_message_);
}

void EditorApp::duplicate_selected_node() {
    ir::Scene* scene = core::active_scene(project_, context_);
    if (scene == nullptr || context_.selection.empty()) {
        status_message_ = "未选中节点";
        return;
    }
    std::size_t index = 0;
    if (!core::entity_to_node_index(context_.selection.active(), &index)
        || index >= scene->nodes.size()) {
        return;
    }
    ir::Node copy = scene->nodes[index];
    copy.id = core::next_node_id(*scene);
    copy.title += " 副本";
    copy.editor_x += 48.0f;
    copy.editor_y += 48.0f;
    context_.commands.dispatch(std::make_unique<core::AddNodeCommand>(
        scene, std::move(copy), &context_.selection));
    status_message_ = "已复制节点";
}

void EditorApp::run_from_node(const std::string& scene_id, const std::string& node_id) {
    enter_game(scene_id, node_id);
}

void EditorApp::focus_node(const std::string& scene_id, const std::string& node_id) {
    if (!core::select_node(project_, context_, scene_id, node_id)) return;
    const ir::Scene* scene = project_.find_scene(scene_id);
    if (scene == nullptr || node_graph_ == nullptr) return;
    for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
        if (scene->nodes[i].id == node_id) {
            node_graph_->request_focus(i);
            break;
        }
    }
    status_message_ = "已定位节点：" + node_id;
}

std::size_t EditorApp::validate_and_log() {
    ir::ValidationOptions options;
    options.asset_root = "assets/";
    options.check_resource_files = true;
    const ir::ValidationReport report = ir::validate_project(project_, options);

    log_console("校验结果：" + std::to_string(report.errors) + " 错误 / "
                + std::to_string(report.warnings) + " 警告 / "
                + std::to_string(report.infos) + " 提示");

    std::size_t printed = 0;
    for (const ir::ValidationIssue& issue : report.issues) {
        if (issue.severity == ir::IssueSeverity::Info) continue;
        if (printed >= 8) {
            log_console("… 其余问题见「校验」面板");
            break;
        }
        std::string line = std::string("[") + ir::severity_label(issue.severity) + "] ";
        if (!issue.node_title.empty()) line += issue.node_title + "：";
        line += issue.message;
        log_console(line);
        ++printed;
    }
    return report.errors;
}

void EditorApp::reset_after_project_change() {
    if (game_mode_) exit_game();
    ++context_.project_generation; // 先递增：后面的面板清理都以此为准
    context_.commands.clear_history();
    context_.selection.clear();
    context_.active_scene = project_.entry_scene;
    if (project_.find_scene(context_.active_scene) == nullptr && !project_.scenes.empty()) {
        context_.active_scene = project_.scenes.front().id;
    }
    const ir::Scene* scene = project_.find_scene(context_.active_scene);
    if (scene != nullptr && !scene->nodes.empty()) {
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (scene->nodes[i].id == scene->entry_node) {
                context_.selection.set_single(core::node_entity(i));
                break;
            }
        }
    }
    resources_.register_project(project_);

    // 面板里可能还挂着一个未提交的界面事务（拖到一半切工程）。它的快照属于旧工程，
    // 留着会在下一帧与新布局比 diff，撤销时把旧界面写进新工程。
    if (ui_designer_ != nullptr) ui_designer_->cancel_pending_edit();

    // 切到新工程：磁盘上那份就是当前状态，编辑基线同步到这里。
    saved_edit_generation_ = edit_generation_;
}

// ---------------------------------------------------------------------------
// 新建工程：模态向导 + 空白工程生成
// ---------------------------------------------------------------------------

void EditorApp::open_new_project_wizard() {
    // 每次打开都把字段重置成默认值，避免上一次填写残留
    new_project_name_ = "未命名工程";
    new_project_scene_ = "第一幕";
    new_project_opening_say_ = true;
    new_project_wizard_open_ = true;
}

void EditorApp::create_new_project(const std::string& name, const std::string& scene_title,
                                   bool opening_say, int template_index) {
    // 按向导选的起始模板生成工程：
    //   0 = 空白工程（原行为）：结构完整但内容空，由作者从零搭。
    //   1 = 多结局模板：一张「好感度 → 3 结局」的完整分支图。
    //   2 = 画廊+存档模板：演示 CG 鉴赏与存档怎么接进剧情。
    //   3 = 选项影响结局：三个选项各自通向独立结局（选项即岔路）。
    // 三者都走同一套 reset 流程，差别只在初始 IR 数据。
    switch (template_index) {
        case 1: project_ = ir::make_multi_ending_template(); break;
        case 2: project_ = ir::make_gallery_save_template(); break;
        case 3: project_ = ir::make_choice_branching_template(); break;
        default: project_ = ir::make_empty_project(name, scene_title, opening_say); break;
    }
    // 模板自带工程名/场景名，但尊重作者在向导里填的名字（空白工程 name 已在生成时用上）。
    if (template_index > 0 && !name.empty()) project_.name = name;
    // 复用既有切换清理：退出游戏模式 + 推进 project_generation + 清命令历史 +
    // 重置选区 + 取消未提交的界面事务 + 注册资源（空表）。顺序与 load_project_from_disk
    // 完全一致，漏掉任一步都可能让撤销/面板写到旧工程的悬空指针。
    reset_after_project_change();
    // 新工程尚未落盘：置空路径回到「未保存」状态，标题栏显示「（未保存）」，
    // 此时 Ctrl+S 会退化为「另存为」。
    project_path_.clear();
    sync_asset_root(); // 无路径 → 回退到相对 cwd 的 assets/（保持既有行为）

    status_message_ = "已创建工程：" + project_.name;
    log_console(status_message_);
    log_console(kNewProjectNextSteps); // 起步指引：文案集中在 kNewProjectNextSteps 一处

    // 引导保存：新工程没对应磁盘文件，直接弹「另存为」让作者选存放位置。
    // 作者取消也无妨——路径保持空，之后随时 Ctrl+S 会再弹另存为。
    save_project_as_dialog();
}

void EditorApp::draw_new_project_wizard() {
    // 首次进入先 OpenPopup，之后每帧 BeginPopupModal 维持模态窗口
    if (!ImGui::IsPopupOpen("新建工程")) ImGui::OpenPopup("新建工程");
    ImGui::SetNextWindowSize(ImVec2(440, 0), ImGuiCond_Appearing);

    bool open = true;
    if (!ImGui::BeginPopupModal("新建工程", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        // 弹窗被关闭（点 X 或 Esc）：同步标志，下一帧不再尝试绘制
        if (!open) new_project_wizard_open_ = false;
        return;
    }

    ImGui::TextDisabled("从零创建一个工程。可选空白起步，或用现成模板快速上手。");
    ImGui::Separator();

    ImGui::InputText("工程名", &new_project_name_);
    ImGui::InputText("初始场景名", &new_project_scene_);
    ImGui::SetItemTooltip("初始场景的显示名，内部 id 固定为 main。");

    // 起始模板：空白 = 原行为；三个现成模板各教一种核心范式，改成自己的故事即可。
    // 对非程序员这是最大的冷启动助力——不用面对空节点图不知所措。
    const char* kTemplates[] = {
        "空白工程（从零搭）",
        "多结局模板（好感度→3 结局）",
        "画廊+存档模板（CG 鉴赏+16 槽存档）",
        "选项影响结局（选项即岔路）",
    };
    ImGui::Combo("起始模板", &new_project_template_, kTemplates, 4);
    if (new_project_template_ > 0) {
        // 每个模板自带完整对白，开场对白示范 checkbox 对它们无意义，置灰。
        const char* tip = "";
        switch (new_project_template_) {
            case 1: tip = "自带「选择→好感度→3 个结局」分支链，打开就能运行。\n"
                          "把对白换成你的故事、调好感度阈值即可。"; break;
            case 2: tip = "演示画廊(CG 鉴赏)与存档怎么接进剧情：关键节点放不同背景\n"
                          "就自动解锁 CG、每个结局自动进结局表。分支极简，聚焦机制。"; break;
            case 3: tip = "三个选项各自通向独立展开的结局，不加数值不累积。\n"
                          "与多结局模板相对：那个教累积分流，这个教选项即岔路。"; break;
        }
        ImGui::SetItemTooltip(tip);
        ImGui::BeginDisabled();
        ImGui::Checkbox("创建开场对白示范", &new_project_opening_say_);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("模板自带对白，此选项不适用。");
    } else {
        ImGui::Checkbox("创建开场对白示范", &new_project_opening_say_);
        ImGui::SetItemTooltip("勾选后初始场景会有一句占位对白，打开编辑器就有内容可改。\n"
                              "不勾则初始节点为空，由你从节点图右键新增指令。");
    }

    ImGui::Separator();
    if (ImGui::Button("创建", ImVec2(120, 0))) {
        // 有未保存改动时先弹确认门，作者点「继续」才真的清空当前工程另建。
        const std::string name = new_project_name_;
        const std::string scene = new_project_scene_;
        const bool opening = new_project_opening_say_;
        const int tmpl = new_project_template_;
        request_project_switch([this, name, scene, opening, tmpl]() {
            create_new_project(name, scene, opening, tmpl);
            new_project_wizard_open_ = false;
        }, "新建工程");
        // 这里无论是否弹确认都关掉向导本身；若弹了确认门，确认后 execute_pending_switch 执行动作。
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("取消", ImVec2(120, 0))) {
        new_project_wizard_open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// 导出向导：编辑器只做「导出前校验 + 调 tools/export_player.py + 展示产物」。
// 打包逻辑（按 dumpbin 依赖拷 DLL、复制 assets、写玩法说明）全在脚本里，
// 这里绝不重写一遍——C++ 里重写就会和脚本漂移，出问题修两处。
// ---------------------------------------------------------------------------

#ifdef _WIN32

// 从 exe 所在目录向上找 engine 根：脚本必须在这一级跑，它用相对路径找
// build-release / assets / dist。exe 在 build-app/ 或 build-release/ 下，
// 上一级就是根。返回窄字符 UTF-8 路径，供展示与日志用。
static std::string find_engine_root_for_export() {
    char exe_dir[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameA(nullptr, exe_dir, MAX_PATH);
    std::string current = (length > 0) ? std::string(exe_dir) : std::string();
    const std::size_t slash = current.find_last_of("\\/");
    current = (slash == std::string::npos) ? std::string() : current.substr(0, slash);

    for (std::string dir = current; !dir.empty();) {
        const std::string marker = dir + "\\tools\\export_player.py";
        if (GetFileAttributesA(marker.c_str()) != INVALID_FILE_ATTRIBUTES) return dir;
        const std::size_t up = dir.find_last_of("\\/");
        if (up == std::string::npos) break;
        dir = dir.substr(0, up);
    }
    return current; // 找不到 marker 就退回 exe 目录，preflight 会报脚本缺失
}

static std::wstring utf8_to_wide(const std::string& utf8) {
    if (utf8.empty()) return std::wstring();
    const int size = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(),
                                         static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (size > 0) {
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), static_cast<int>(utf8.size()),
                            &wide[0], size);
    }
    return wide;
}

static std::string wide_to_utf8(const std::wstring& wide) {
    if (wide.empty()) return std::string();
    const int size = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(),
                                         static_cast<int>(wide.size()), nullptr, 0,
                                         nullptr, nullptr);
    std::string utf8(static_cast<std::size_t>(size), '\0');
    if (size > 0) {
        WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), static_cast<int>(wide.size()),
                            &utf8[0], size, nullptr, nullptr);
    }
    return utf8;
}

// PATH 里能否找到 python.exe：找不到就别让作者点导出，点了也是静默失败。
static bool python_on_path() {
    wchar_t found[MAX_PATH] = {};
    return SearchPathW(nullptr, L"python.exe", nullptr, MAX_PATH, found, nullptr) != 0;
}

// dumpbin /DEPENDENTS 报出的 gal_player.exe 依赖里有没有调试运行库。
// 复用 export_check.h 的纯函数（test_engine 直接测它），这里只负责拉起 dumpbin。
static bool player_uses_debug_crt(const std::string& player_exe, std::string* report) {
    *report = std::string();
    // dumpbin 只在装了 VS/Build Tools 的机器上有；没有就跳过这道检查，
    // 让脚本在打包时再如实报告（脚本自己也做一遍同样的检测）。
    wchar_t dumpbin[MAX_PATH] = {};
    if (SearchPathW(nullptr, L"dumpbin.exe", nullptr, MAX_PATH, dumpbin, nullptr) == 0) {
        *report = "（未找到 dumpbin，跳过调试运行库预检；脚本导出时会再核对一遍）";
        return false;
    }
    const std::string cmd = wide_to_utf8(dumpbin) + " /DEPENDENTS \"" + player_exe + "\"";
    FILE* pipe = _popen(cmd.c_str(), "rb");
    if (pipe == nullptr) return false;
    std::string output;
    char buffer[512];
    while (fgets(buffer, sizeof(buffer), pipe) != nullptr) output += buffer;
    _pclose(pipe);
    *report = output;
    return !core::debug_crt_dependencies(output).empty();
}

#endif // _WIN32

bool EditorApp::has_unsaved_changes() const {
    // 用单调编辑计数而不是 history_size()：undo 会把栈变短，会被误判成"没改过"。
    return edit_generation_ != saved_edit_generation_;
}

// ---------------------------------------------------------------------------
// 切换工程前的「未保存改动」确认门
//
// 为什么要有：作者改了工程没保存，点「打开工程 / 载入示例 / 最近打开 / 新建」会
// 直接替换 project_ 并清掉命令历史——未保存的改动全丢，且不可恢复。公开前必修。
// 干净工程立即执行；有改动则把动作暂存进 pending_switch_，弹模态确认再执行。
// ---------------------------------------------------------------------------
void EditorApp::request_project_switch(std::function<void()> action, const char* what) {
    if (!has_unsaved_changes()) {
        action(); // 没有未保存改动，直接切换
        return;
    }
    pending_switch_ = std::move(action);
    pending_switch_what_ = what == nullptr ? "切换工程" : what;
    switch_confirm_open_ = true;
    ImGui::OpenPopup("##switch_confirm");
}

void EditorApp::draw_switch_confirm_modal() {
    if (ImGui::BeginPopupModal("##switch_confirm", &switch_confirm_open_,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextWrapped("当前工程有未保存的改动，%s将丢弃这些改动。", pending_switch_what_.c_str());
        ImGui::TextDisabled("建议先「工程 → 保存工程」(Ctrl+S) 再继续。");
        ImGui::Separator();
        const float w = 160.0f;
        if (ImGui::Button("继续（丢弃改动）", ImVec2(w, 0))) {
            execute_pending_switch();
            ImGui::CloseCurrentPopup();
            switch_confirm_open_ = false;
        }
        ImGui::SameLine();
        if (ImGui::Button("取消", ImVec2(w, 0))) {
            pending_switch_ = nullptr;
            ImGui::CloseCurrentPopup();
            switch_confirm_open_ = false;
        }
        ImGui::EndPopup();
    }
}

void EditorApp::execute_pending_switch() {
    // 拷贝后清空：动作里可能再次 request_project_switch（如新建后再切），
    // 不能在执行中途改 pending_switch_ 自身。
    std::function<void()> action;
    pending_switch_.swap(action);
    if (action) action();
}

void EditorApp::sync_asset_root() {
    std::string root = gal::util::asset_root_for_project(project_path_);
    // ★ 修复背景/立绘退化成占位图形：示例工程（未保存，project_path_ 空）时
    //   asset_root_for_project 回退到相对 cwd 的 "assets/"，但 exe 常在 build-app/Debug
    //   等深层目录，那里没有 assets/ -> 背景图/立绘全找不到，画占位剪影。修复：当推导出的
    //   assets/ 目录确实不存在时，从 exe 目录（SDL_GetBasePath）向上逐级回溯定位真实
    //   assets/（源码树 engine/assets/）。已保存的工程走 asset_root_for_project 正常路径，
    //   其 assets/ 存在则不受影响；两层都找不到才保持默认（此时确实无资源，占位是正确的）。
    if (!gal::util::file_exists_utf8(root)) {
        if (const char* base = SDL_GetBasePath()) {
            const std::string walkup = gal::util::find_assets_root_walkup(base);
            if (!walkup.empty()) root = walkup;
        }
    }
    resources_.set_root(root);
    if (asset_browser_ != nullptr) asset_browser_->set_asset_root(root);
    // 校验面板的资源存在性检查也要用同一个真实 assets 根，否则工程保存到自定义
    // 目录后会相对 cwd 找资源，对每个资源误报"资源文件缺失"。
    if (validation_ != nullptr) validation_->set_asset_root(root);
}


void EditorApp::open_export_wizard() {
    export_log_.clear();
    export_check_log_.clear();
    export_output_dir_.clear();
    export_phase_ = ExportPhase::Idle;
    export_exit_code_ = -1;
    export_running_ = false;
    export_wizard_open_ = true;

#ifdef _WIN32
    export_engine_root_ = find_engine_root_for_export();
    export_output_dir_ = core::export_output_dir(export_engine_root_, project_.name);
    export_has_python_ = python_on_path();
    run_export_preflight();
#endif
}

bool EditorApp::run_export_preflight() {
    export_check_log_.clear();
    export_debug_crt_ = false;
    export_blocked_ = false;

#ifdef _WIN32
    std::string line;
    // ① 脚本得存在：这是整个导出的执行体，缺了后面全白搭。
    const std::string script = export_engine_root_ + "\\tools\\export_player.py";
    if (GetFileAttributesA(script.c_str()) == INVALID_FILE_ATTRIBUTES) {
        export_check_log_ += "[阻断] 找不到 tools/export_player.py：" + script + "\n";
        export_blocked_ = true;
    } else {
        export_check_log_ += "[OK] 打包脚本 tools/export_player.py\n";
    }

    // ② 必须 Release 构建：Debug 包依赖调试运行库，别人机器双击打不开。
    //    这是 export_player.py 里反复强调的坑，编辑器里提前拦一道。
    const std::string player = export_engine_root_ + "\\build-release\\gal_player.exe";
    if (GetFileAttributesA(player.c_str()) == INVALID_FILE_ATTRIBUTES) {
        export_check_log_ += "[阻断] 找不到 build-release\\gal_player.exe\n";
        export_check_log_ += "        请先用 Release + 静态运行库构建：\n";
        export_check_log_ += "        cmake --build build-release --target gal_player\n";
        export_blocked_ = true;
    } else {
        std::string dumpbin_report;
        export_debug_crt_ = player_uses_debug_crt(player, &dumpbin_report);
        if (export_debug_crt_) {
            export_check_log_ += "[阻断] gal_player.exe 是 Debug 构建（依赖调试运行库）\n";
            export_check_log_ += "        Debug 包在没装 Visual Studio 的机器上打不开。\n";
            export_check_log_ += "        请用 Release + 静态运行库重新构建 build-release。\n";
            export_blocked_ = true;
        } else {
            export_check_log_ += "[OK] build-release\\gal_player.exe 为 Release 构建\n";
            if (!dumpbin_report.empty() &&
                dumpbin_report.find("dumpbin") == std::string::npos) {
                export_check_log_ += "        " + dumpbin_report;
            }
        }
    }

    // ③ Python：脚本是子进程调的，没 Python 就没导出。
    if (export_has_python_) {
        export_check_log_ += "[OK] 已找到 python.exe（打包脚本由它执行）\n";
    } else {
        export_check_log_ += "[阻断] PATH 里找不到 python.exe，无法执行打包脚本\n";
        export_blocked_ = true;
    }

    // ④ 工程得先落盘：脚本读的是磁盘上的 project.gal.json，未保存的改动不进包。
    if (project_path_.empty()) {
        export_check_log_ += "[阻断] 工程尚未保存到磁盘（Ctrl+S 保存后再导出）\n";
        export_blocked_ = true;
    } else {
        export_check_log_ += "[OK] 工程文件：" + project_path_ + "\n";
        if (has_unsaved_changes()) {
            export_check_log_ += "[提示] 有未保存的修改，导出前请先 Ctrl+S 保存\n";
            export_blocked_ = true;
        }
    }

    // ⑤ 缺失资源只警告不阻断：脚本整目录拷 assets，缺文件导出后是占位色，
    //    不是打不开的坏包。作者看到警告可以决定先补图再导。
    const std::vector<std::string> missing = core::find_missing_resources(project_, "assets/");
    if (!missing.empty()) {
        export_check_log_ += "[警告] 有 " + std::to_string(missing.size())
                           + " 个引用资源在 assets/ 下缺失：\n";
        for (std::size_t i = 0; i < missing.size() && i < 8; ++i) {
            export_check_log_ += "        " + missing[i] + "\n";
        }
        if (missing.size() > 8) {
            export_check_log_ += "        … 其余见「资源」面板的缺失过滤\n";
        }
    } else {
        export_check_log_ += "[OK] 引用资源在 assets/ 下均可读到\n";
    }

    return !export_blocked_;
#else
    export_check_log_ = "当前平台未实现导出向导，请用命令行 python tools/export_player.py";
    export_blocked_ = true;
    return false;
#endif
}

void EditorApp::run_export() {
#ifdef _WIN32
    if (export_running_.load()) return;
    if (export_thread_.joinable()) export_thread_.join();

    export_phase_ = ExportPhase::Exporting;
    export_log_.clear();
    export_running_ = true;
    export_exit_code_ = -1;

    // 脚本用相对路径找 build-release / assets / dist，所以工作目录必须是 engine 根。
    const std::wstring work_dir = utf8_to_wide(export_engine_root_);
    const std::string command_line =
        "python -X utf8 tools/export_player.py"
        " --build-dir build-release"
        " --project \"" + project_path_ + "\"";
    const std::wstring cmd = utf8_to_wide(command_line);

    export_thread_ = std::thread([this, cmd, work_dir]() {
        // -X utf8 让脚本 stdout 走 UTF-8，避免 GBK 控制台把中文产物路径打乱码；
        // 2>&1 合并 stderr，报错信息也能进日志。
        SECURITY_ATTRIBUTES inheritable;
        inheritable.nLength = sizeof(inheritable);
        inheritable.bInheritHandle = TRUE;
        inheritable.lpSecurityDescriptor = nullptr;

        HANDLE read_end = nullptr;
        HANDLE write_end = nullptr;
        if (!CreatePipe(&read_end, &write_end, &inheritable, 0)) {
            std::lock_guard<std::mutex> guard(export_log_mutex_);
            export_log_ += "[错误] 创建输出管道失败\n";
            export_exit_code_ = -1;
            export_running_ = false;
            return;
        }
        // 读端不能被子进程继承，否则管道永远不会关闭、读端会一直阻塞。
        SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW startup;
        ZeroMemory(&startup, sizeof(startup));
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdOutput = write_end;
        startup.hStdError = write_end;
        startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

        PROCESS_INFORMATION process;
        ZeroMemory(&process, sizeof(process));

        std::vector<wchar_t> mutable_cmd(cmd.c_str(), cmd.c_str() + cmd.size() + 1);
        const BOOL created = CreateProcessW(
            nullptr, mutable_cmd.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW, // 不闪黑框：作者是点按钮，不是开终端
            nullptr, work_dir.c_str(), &startup, &process);
        CloseHandle(write_end); // 父进程必须关掉写端，否则读不到 EOF

        if (!created) {
            const DWORD error = GetLastError();
            std::lock_guard<std::mutex> guard(export_log_mutex_);
            export_log_ += "[错误] 无法启动 python 子进程（Win32 错误码 "
                         + std::to_string(error) + "）\n";
            CloseHandle(read_end);
            export_exit_code_ = -1;
            export_running_ = false;
            return;
        }

        // 逐块读脚本输出，边读边进日志：导出中作者能看到进度，而不是干等。
        std::string output;
        char buffer[1024];
        DWORD read = 0;
        for (;;) {
            if (!ReadFile(read_end, buffer, sizeof(buffer), &read, nullptr) || read == 0) break;
            output.append(buffer, buffer + read);
        }
        CloseHandle(read_end);

        WaitForSingleObject(process.hProcess, INFINITE);
        DWORD code = 0;
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);

        std::lock_guard<std::mutex> guard(export_log_mutex_);
        export_log_ = output; // 整体替换：脚本输出一次性可读，且重导不叠加旧日志
        export_exit_code_ = static_cast<int>(code);
        export_running_ = false;
    });
#endif
}

void EditorApp::open_export_folder() {
#ifdef _WIN32
    const std::wstring directory = utf8_to_wide(export_output_dir_);
    if (directory.empty()) return;
    // ShellExecuteEx 需要 COM，编辑器主循环里首次调用前初始化一次即可。
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SHELLEXECUTEINFOW info;
    ZeroMemory(&info, sizeof(info));
    info.cbSize = sizeof(info);
    info.lpVerb = L"explore";            // 在文件管理器里打开目录本身
    info.lpFile = directory.c_str();
    info.nShow = SW_SHOWNORMAL;
    ShellExecuteExW(&info);
#endif
}

void EditorApp::draw_export_wizard() {
    if (!ImGui::IsPopupOpen("导出玩家版")) ImGui::OpenPopup("导出玩家版");
    ImGui::SetNextWindowSize(ImVec2(620, 0), ImGuiCond_Appearing);

    bool open = true;
    if (!ImGui::BeginPopupModal("导出玩家版", &open, ImGuiWindowFlags_AlwaysAutoResize)) {
        if (!open) export_wizard_open_ = false;
        return;
    }

    ImGui::TextDisabled("把当前工程打包成「双击就能玩」的独立目录（不含编辑器）。");
    ImGui::Separator();

    // 产物结构说明：作者需要知道导出的是什么、要发哪些文件给别人。
    ImGui::Text("产物结构：");
    ImGui::BulletText("dist/%s/", core::safe_export_dir_name(project_.name).c_str());
    ImGui::Indent();
    ImGui::BulletText("%s.exe   独立播放器（不含编辑器）",
                      core::safe_export_dir_name(project_.name).c_str());
    ImGui::BulletText("assets/           资源目录（图片 / 音频）");
    ImGui::BulletText("project.gal.json  工程数据");
    ImGui::BulletText("玩法说明.txt");
    ImGui::Unindent();
    ImGui::TextDisabled("必须用 Release 构建（build-release），Debug 包别人打不开。");

    ImGui::Separator();
    ImGui::Text("导出前校验：");
    ImGui::BeginChild("export_check", ImVec2(0, 150), true,
                      ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::TextUnformatted(export_check_log_.c_str());
    ImGui::EndChild();

    if (ImGui::Button("重新校验")) run_export_preflight();
    ImGui::SameLine();
    ImGui::TextDisabled("目标目录：%s", export_output_dir_.c_str());

    ImGui::Separator();

    // 导出按钮：校验没过或正在导出时置灰，避免打出已知坏包。
    ImGui::BeginDisabled(export_blocked_ || export_phase_ == ExportPhase::Exporting);
    if (ImGui::Button("一键导出", ImVec2(140, 0))) run_export();
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (export_phase_ == ExportPhase::Exporting) {
        ImGui::TextDisabled("正在导出…");
    } else if (export_phase_ == ExportPhase::Done) {
        ImGui::TextColored(ImVec4(0.4f, 0.8f, 0.4f, 1.0f), "导出完成");
    } else if (export_phase_ == ExportPhase::Failed) {
        ImGui::TextColored(ImVec4(0.9f, 0.4f, 0.4f, 1.0f), "导出失败（见日志）");
    } else {
        ImGui::TextDisabled("校验通过后可导出");
    }

    // 脚本输出：子进程跑在后台线程，这里只读共享日志，不阻塞主循环。
    {
        std::lock_guard<std::mutex> guard(export_log_mutex_);
        if (!export_log_.empty()) {
            ImGui::Separator();
            ImGui::Text("导出日志：");
            ImGui::BeginChild("export_log", ImVec2(0, 180), true,
                              ImGuiWindowFlags_HorizontalScrollbar);
            // 保持滚动到底：新输出进来时作者看到的是最新进度。
            if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) {
                ImGui::SetScrollHereY(1.0f);
            }
            ImGui::TextUnformatted(export_log_.c_str());
            ImGui::EndChild();
        }
    }

    // 后台线程结束后置相位：Done 才给「打开文件夹」，Failed 让作者看日志。
    if (export_phase_ == ExportPhase::Exporting && !export_running_.load()) {
        export_phase_ = (export_exit_code_.load() == 0) ? ExportPhase::Done
                                                       : ExportPhase::Failed;
        if (export_phase_ == ExportPhase::Done) {
            status_message_ = "已导出到 " + export_output_dir_;
            log_console("导出完成：" + export_output_dir_);
        } else {
            status_message_ = "导出失败，退出码 " + std::to_string(export_exit_code_.load());
            log_console(status_message_);
        }
    }

    if (export_phase_ == ExportPhase::Done) {
        ImGui::Separator();
        ImGui::Text("输出目录：");
        ImGui::TextWrapped("%s", export_output_dir_.c_str());
        if (ImGui::Button("打开文件夹", ImVec2(140, 0))) open_export_folder();
        ImGui::SameLine();
        ImGui::TextDisabled("把整个目录发给别人即可游玩");
    }

    if (ImGui::Button("关闭", ImVec2(120, 0))) {
        export_wizard_open_ = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// ---------------------------------------------------------------------------
// 菜单
// ---------------------------------------------------------------------------

void EditorApp::draw_menu_bar() {
    if (!ImGui::BeginMenuBar()) return;

    ir::Scene* scene = core::active_scene(project_, context_);
    ir::Node* node = core::selected_node(project_, context_);

    if (ImGui::BeginMenu("工程")) {
        // 新建工程：打开模态向导，生成空白但结构完整的工程（与下方「载入示例工程」并存）
        if (ImGui::MenuItem("新建工程…")) open_new_project_wizard();
        ImGui::Separator();
        // 打开工程：弹原生文件对话框，选中 .gal.json 后替换当前工程
        // （加载 + 清命令历史/选区/推进代次都在 load_project_from_disk 里做）
        if (ImGui::MenuItem("打开工程…", "Ctrl+O")) open_project_dialog();
        if (ImGui::MenuItem("保存工程", "Ctrl+S")) save_project();
        // 另存为：写到新路径，成功后当前工程切换到该路径
        if (ImGui::MenuItem("另存为…")) save_project_as_dialog();
        if (ImGui::MenuItem("校验工程")) validate_and_log();
        // 导出由 tools/export_player.py 完成：编译交给 CMake，脚本只做打包。
        // 这里打开导出向导（模态弹窗）：导出前校验 + 一键调脚本 + 打开产物目录，
        // 让作者不碰命令行就能发布。真正的打包逻辑仍全在脚本里，C++ 只负责调它。
        if (ImGui::MenuItem("导出玩家版可执行包…")) open_export_wizard();
        // 最近打开：直接跳回某个真实工程，不用每次都翻目录
        if (!recent_paths_.empty()) {
            ImGui::Separator();
            if (ImGui::BeginMenu("最近打开")) {
                for (const std::string& recent : recent_paths_) {
                    const std::size_t slash = recent.find_last_of("/\\");
                    const std::string name = slash == std::string::npos
                        ? recent : recent.substr(slash + 1);
                    // tooltip 给全路径，菜单项只显示文件名，避免长路径把菜单撑宽
                    if (ImGui::MenuItem(name.c_str())) {
                        std::string opening = recent;
                        request_project_switch([this, opening]() { load_project_from_disk(opening); },
                                               "打开工程");
                    }
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", recent.c_str());
                }
                ImGui::EndMenu();
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("载入示例工程")) {
            // 必须先退出游戏：runner_ 持有旧 project_ 的节点裸指针，
            // 直接赋值会让 current_node_ 悬空（下次 advance 即 UAF）。
            // 有未保存改动时先弹确认门，作者点「继续」才真的替换。
            request_project_switch([this]() {
                project_ = ir::make_sample_project();
                reset_after_project_change();
                project_path_.clear(); // 示例工程不对应磁盘文件，回到「未保存」状态
                sync_asset_root();     // 无路径 → 回退到相对 cwd 的 assets/
                status_message_ = "已载入标准示例工程";
                log_console(status_message_);
            }, "载入示例工程");
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("场景")) {
        if (ImGui::MenuItem("新建场景")) create_scene();
        const bool can_delete = project_.scenes.size() > 1 && scene != nullptr;
        if (ImGui::MenuItem("删除当前场景", nullptr, false, can_delete) && scene != nullptr) {
            delete_scene(scene->id);
        }
        if (ImGui::MenuItem("设为入口场景", nullptr, false, scene != nullptr) && scene != nullptr) {
            set_entry_scene(scene->id);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("节点")) {
        if (ImGui::BeginMenu("新增节点")) {
            for (const ir::ActionMetaEntry& entry : ir::kActionMeta) {
                if (ImGui::MenuItem(entry.label_zh)) create_node(entry.type);
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        const bool has_node = node != nullptr && scene != nullptr;
        if (ImGui::MenuItem("复制节点", "Ctrl+D", false, has_node)) duplicate_selected_node();
        if (ImGui::MenuItem("删除节点", "Delete", false, has_node)) delete_selected_node();
        if (ImGui::MenuItem("从此节点开始运行", "F6", false, has_node)) {
            run_from_node(scene->id, node->id);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("运行")) {
        if (!game_mode_ && ImGui::MenuItem("▶ 运行游戏", "F5")) enter_game();
        if (game_mode_ && ImGui::MenuItem("■ 返回编辑器", "Esc")) exit_game();
        if (game_mode_) {
            ImGui::Separator();
            if (ImGui::MenuItem("存档 / 读档界面", "Tab")) {
                const bool open = !save_overlay_;
                close_overlays();
                game::set_save_load_mode(false);
                save_overlay_ = open;
            }
            if (ImGui::MenuItem("回看", "H")) backlog_overlay_ = !backlog_overlay_;
            if (ImGui::MenuItem("设置", "F1")) settings_overlay_ = !settings_overlay_;
            if (ImGui::MenuItem("自动播放", nullptr, stage_.auto_mode())) {
                stage_.set_auto_mode(!stage_.auto_mode());
            }
            ImGui::Separator();
            // 快捷键不再兼任快存：Ctrl 已用于「按住跳过已读」，
            // 若同时响应 Ctrl+S，按住跳过时碰到 S 就会覆盖槽位。
            if (ImGui::MenuItem("快速存档（槽位 16）")) save_game(16);
            if (ImGui::MenuItem("快速读档（槽位 16）")) load_game(16);
        }
        ImGui::EndMenu();
    }

    if (!game_mode_) {
        if (ImGui::BeginMenu("编辑")) {
            const std::string undo_label = context_.commands.can_undo()
                ? "撤销 " + context_.commands.undo_label() : "撤销";
            const std::string redo_label = context_.commands.can_redo()
                ? "重做 " + context_.commands.redo_label() : "重做";
            if (ImGui::MenuItem(undo_label.c_str(), "Ctrl+Z", false, context_.commands.can_undo())) {
                context_.commands.undo();
            }
            if (ImGui::MenuItem(redo_label.c_str(), "Ctrl+Y", false, context_.commands.can_redo())) {
                context_.commands.redo();
            }
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("视图")) {
            // 菜单项由注册表驱动，新增面板（如「界面设计」）注册后会自动出现在这里，
            // 避免每加一个面板就要手写一遍勾选项、两处可见性各自为政。
            for (const auto& panel : panels_.panels()) {
                bool visible = panel->visible();
                if (ImGui::MenuItem(std::string(panel->title()).c_str(), nullptr, visible)) {
                    panel->set_visible(!visible);
                }
            }
            ImGui::EndMenu();
        }
    }

    if (ImGui::BeginMenu("主题")) {
        if (ImGui::MenuItem("深色")) {
            context_.theme = gal::ui::Theme::builtin_dark();
            theme_.set_theme(context_.theme);
        }
        if (ImGui::MenuItem("浅色")) {
            context_.theme = gal::ui::Theme::builtin_light();
            theme_.set_theme(context_.theme);
        }
        if (ImGui::MenuItem("甜蜜女友风（樱粉）")) {
            context_.theme = gal::ui::Theme::builtin_sweet();
            theme_.set_theme(context_.theme);
        }
        if (ImGui::MenuItem("Summer Pockets 风（海蓝）")) {
            context_.theme = gal::ui::Theme::builtin_summerpockets();
            theme_.set_theme(context_.theme);
        }
        ImGui::EndMenu();
    }

    if (!status_message_.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("  %s", status_message_.c_str());
    }
    ImGui::EndMenuBar();

    // 模态弹窗画在菜单栏之外（BeginPopupModal 不能嵌在 BeginMenuBar 里），
    // 由 new_project_wizard_open_ 控制是否显示。
    if (new_project_wizard_open_) draw_new_project_wizard();
    // 导出向导同理：模态弹窗与菜单栏平级，由 export_wizard_open_ 控制显示。
    if (export_wizard_open_) draw_export_wizard();
    // 切换工程的未保存确认门：switch_confirm_open_ 为真时，每帧补一次 OpenPopup
    // （BeginPopupModal 只在被调用时有效，切换入口可能在任意子菜单里触发的）。
    if (switch_confirm_open_) {
        ImGui::OpenPopup("##switch_confirm");
        draw_switch_confirm_modal();
    }
}

bool EditorApp::initialize(const std::string& title) {
    gal::ui_imgui::SdlImguiHost::Config host_config;
    host_config.title = title;
    host_config.docking = true; // 编辑器需要 DockSpace，播放器不需要
    if (!host_.create(host_config)) return false;

    resources_.register_project(project_);
    audio_.init();

    // 统计工程被编辑的次数（单调计数，undo 不回退）：导出向导靠它判断
    // 「有没有未保存的改动」，决定是否提示作者先 Ctrl+S 再导出。
    context_.commands.add_observer([this](core::CommandBus&, const core::Command&) {
        ++edit_generation_;
    });

    // 界面布局指针常驻：面板改的是 project_.ui 里的值，舞台下一帧就会用新值，
    // 所以编辑器里拖完立刻能看到效果，不需要重启或重新进游戏。
    stage_.set_ui_layout(&project_.ui);

    // 与播放器同一套功能栏行为：渲染层只报动作，窗口开关留在 app 层。
    stage_.set_hud_action_handler([this](game::HudAction action) {
        switch (action) {
            case game::HudAction::QuickSave:
                if (runner_ != nullptr) save_game(16);
                break;
            case game::HudAction::QuickLoad:
                if (runner_ != nullptr) load_game(16);
                break;
            case game::HudAction::Save:
                close_overlays();
                game::set_save_load_mode(false);
                save_overlay_ = true;
                break;
            case game::HudAction::Load:
                close_overlays();
                game::set_save_load_mode(true);
                save_overlay_ = true;
                break;
            case game::HudAction::Back:
                // 引擎无历史回退；渲染层把这一项画成禁用态。
                break;
            case game::HudAction::Record:
                // 底栏 RECORD = 记录页；回看仍走 H / 滚轮。
                close_overlays();
                game::set_record_scroll(0);
                record_overlay_ = true;
                break;
            case game::HudAction::Auto:
                stage_.set_auto_mode(!stage_.auto_mode());
                if (stage_.auto_mode()) hud_skip_ = false;
                break;
            case game::HudAction::Skip:
                hud_skip_ = !hud_skip_;
                if (hud_skip_) stage_.set_auto_mode(false);
                break;
            case game::HudAction::Title:
                // 编辑器没有标题画面：与 Esc 的"返回编辑器"同义，避免出现空路径。
                exit_game();
                break;
            case game::HudAction::Quit:
            {
                SDL_Event quit{};
                quit.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
                break;
            }
            case game::HudAction::Settings:
                close_overlays();
                settings_overlay_ = true;
                break;
            case game::HudAction::Hide:
                hud_skip_ = false;
                break;
        }
    });

    stage_.set_rail_action_handler([this](game::RailAction action) {
        switch (action) {
            case game::RailAction::Close:
                stage_.set_hud_hidden(true);
                hud_skip_ = false;
                break;
            case game::RailAction::Voice:
                break;
            case game::RailAction::Record:
                close_overlays();
                backlog_overlay_ = true;
                break;
            case game::RailAction::Lock:
                stage_.set_locked(!stage_.locked());
                if (stage_.locked()) {
                    stage_.set_auto_mode(false);
                    hud_skip_ = false;
                    skip_held_ = false;
                }
                break;
        }
    });

    // 纹理回调：resource_id -> 解析路径 -> TextureManager 解码缓存。
    // 解码失败返回 invalid，RuntimeStage 自动回退占位色块。
    stage_.set_texture_lookup([this](const std::string& resource_id) -> game::StageTexture {
        const std::string path = resources_.resolve(resource_id);
        if (path.empty()) {
            // 与播放器一致：资源 id 无从解析时警告一次，避免预览退化成占位却无任何线索。
            if (warned_missing_.insert(resource_id).second) {
                SDL_Log("[资源缺失] id=\"%s\" 不在工程资源表且不像路径，无从加载（将显示占位图形）",
                        resource_id.c_str());
            }
            return {};
        }
        const game::TextureInfo* info = textures_.load(path);
        if (info == nullptr || !info->valid()) {
            // 路径解析成功但文件加载失败（最常见：图片没打进 assets/）。打印完整路径定位。
            if (warned_missing_.insert(resource_id).second) {
                SDL_Log("[资源缺失] id=\"%s\" 路径=\"%s\" 加载失败（文件不存在？将显示占位图形）",
                        resource_id.c_str(), path.c_str());
            }
            return {};
        }
        return game::StageTexture{info->gl_texture, info->width, info->height};
    });

    // 说话人着色：按对白 speaker（显示名）查角色表取 color。查不到 / 未配色返回 0，
    // RuntimeStage 回退到姓名框主题色。让"樱/主人公"等角色姓名各显示自己的设定色。
    stage_.set_speaker_color_lookup([this](const std::string& speaker) -> ImU32 {
        const gal::ir::Character* ch = gal::ir::find_character_by_name(project_, speaker);
        if (ch == nullptr || ch->color.empty()) return 0;
        bool ok = false;
        const std::uint32_t rgba = gal::ui::Theme::parse_color(ch->color, &ok);
        if (!ok) return 0;
        return gal::util::theme_to_imcol32(rgba);
    });

    // Inspector 的字段真相源是元数据：没有注册就一行都渲染不出来。
    // 放在面板注册之前，保证第一帧绘制时模型已经有字段可建。
    {
        gal::ir::ComponentMeta node_meta;
        node_meta.type_name = "DialogueNode";

        gal::ir::FieldMeta node_id;
        node_id.name = "node_id";
        node_id.label = "节点 ID";
        node_id.group = "标识";
        node_id.order = 1;
        node_id.type.kind = gal::ir::FieldType::String;
        node_id.readonly = true; // id 是引用目标，改了会让跳转/入口全部悬空
        node_meta.fields.push_back(std::move(node_id));

        gal::ir::FieldMeta title;
        title.name = "title";
        title.label = "标题";
        title.group = "标识";
        title.order = 2;
        title.type.kind = gal::ir::FieldType::String;
        node_meta.fields.push_back(std::move(title));

        gal::ir::FieldMeta action_count;
        action_count.name = "action_count";
        action_count.label = "指令数";
        action_count.group = "标识";
        action_count.order = 3;
        action_count.type.kind = gal::ir::FieldType::Int;
        action_count.readonly = true; // 由 actions.size() 推导，不是可赋值字段
        node_meta.fields.push_back(std::move(action_count));

        // speaker 用 String 而非 Enum：示例数据里有「主人公」这类自由文本，
        // 枚举只有 sakura/protagonist，显示与写回都会把内容改错。
        gal::ir::FieldMeta speaker;
        speaker.name = "speaker";
        speaker.label = "说话人";
        speaker.group = "内容";
        speaker.order = 1;
        speaker.type.kind = gal::ir::FieldType::String;
        node_meta.fields.push_back(std::move(speaker));

        gal::ir::FieldMeta text;
        text.name = "text";
        text.label = "对白文本";
        text.group = "内容";
        text.order = 2;
        text.type.kind = gal::ir::FieldType::LocalizedText;
        text.multiline = true;
        node_meta.fields.push_back(std::move(text));

        gal::ir::FieldMeta voice;
        voice.name = "voice";
        voice.label = "语音";
        voice.group = "内容";
        voice.order = 3;
        voice.type.kind = gal::ir::FieldType::AssetRef;
        voice.asset_type_filter = "audio";
        node_meta.fields.push_back(std::move(voice));

        context_.meta.add(std::move(node_meta));
    }

    register_default_panels();
    reset_after_project_change();
    sync_asset_root(); // 面板就绪后按当前 project_path_ 定 assets 根（示例工程空路径→assets/）

    for (const auto& issue : context_.theme.contrast_failures(4.5)) {
        SDL_Log("主题对比度不足: %s / %s = %.2f",
                gal::ui::token_name(issue.foreground),
                gal::ui::token_name(issue.background),
                issue.ratio);
    }

    log_console("标准示例工程「" + project_.name + "」已载入");
    log_console("F5 运行 · F6 从选中节点运行 · Ctrl+S 保存 · Ctrl+Z 撤销");

    // 命令行给了真实工程路径：直接切过去（示例工程只作兜底，避免启动即空白）。
    // load_project_from_disk 内部会再调一次 reset_after_project_change，幂等且安全。
    if (!pending_startup_path_.empty()) {
        load_project_from_disk(pending_startup_path_);
        pending_startup_path_.clear();
    }

    const ir::ValidationReport report = ir::validate_project(project_);
    if (!report.ok()) {
        log_console("工程校验：" + std::to_string(report.errors) + " 个错误，"
                    + std::to_string(report.warnings) + " 个警告（见「校验」面板）");
    }

    // 玩家侧设置与已读标记：文件缺失即首次运行，全部走默认值。
    load_settings();
    apply_settings();
    // 启动即按存档里的窗口设置开窗：全屏 / 上次分辨率在重启后仍然生效。
    gal::game::apply_window_mode(host_.window(), settings_, /*recenter=*/true);

    // ★ 截图冒烟（验证/CI 用，不设环境变量时完全不执行，行为不变）：
    //   GAL_EDITOR_AUTORUN=1  -> 初始化完成即自动进游戏态（免手点 F5，沙箱无鼠标也能测）。
    //   GAL_EDITOR_SHOT=path  -> 进游戏态后把一帧存 PNG 即退出（端到端确认预览渲染）。
    //   GAL_EDITOR_WARMUP=sec -> 演出时钟推进到该秒数再抓（默认 0=进游戏态首帧），让雪/雨铺开。
    //   捕获走 SdlImguiHost 的 post_render_hook（帧已画到 back buffer、swap 之前，读 framebuffer
    //   的唯一正确时机），与播放器 --screenshot 同一套机制。
    if (const char* shot = std::getenv("GAL_EDITOR_SHOT"); shot != nullptr && shot[0] != '\0') {
        screenshot_path_ = shot;
        screenshot_done_ = false;
        if (const char* warm = std::getenv("GAL_EDITOR_WARMUP"); warm != nullptr && warm[0] != '\0') {
            screenshot_warmup_ = static_cast<float>(std::atof(warm));
        }
        host_.set_post_render_hook([this] { capture_frame_png(); });
    }
    if (const char* autorun = std::getenv("GAL_EDITOR_AUTORUN"); autorun != nullptr
        && autorun[0] != '\0' && std::strcmp(autorun, "0") != 0) {
        autorun_pending_ = true;  // run() 首帧进游戏态（此时面板/资源根已就绪）
    }
    // ★ 截图冒烟：GAL_EDITOR_ACTION_VIEW=<node_id> 启动即钻入该节点的 Action 视图，
    //   免手点双击（沙箱无鼠标也能测）。端到端确认 Action 卡片渲染是否正常。
    if (node_graph_ != nullptr) {
        if (const char* av = std::getenv("GAL_EDITOR_ACTION_VIEW"); av != nullptr && av[0] != '\0') {
            node_graph_->enter_action_view(av);
            // 可选：GAL_EDITOR_ACTION_EXPAND=<index> 启动即展开该 Action，弹出内联编辑浮窗，
            // 免手点盒子（沙箱无鼠标也能测）。越界时面板内部会忽略。
            if (const char* ae = std::getenv("GAL_EDITOR_ACTION_EXPAND"); ae != nullptr && ae[0] != '\0') {
                node_graph_->set_action_view_expanded(std::atoi(ae) - 1);  // 1-based -> 0-based
            }
        }
    }
    load_read_marks();
    return true;
}

bool EditorApp::initialize(const std::string& title, const std::string& project_path) {
    // 记下启动路径后走同一套初始化；真正的加载在单参 initialize 尾部执行（控制台已就绪）。
    // 这样命令行启动即打开真实工程，加载失败也回退示例工程，编辑器不会空白。
    pending_startup_path_ = project_path;
    return initialize(title);
}

void EditorApp::save_project() {
    // 没有当前工程路径（如首次启动的示例工程）时，Ctrl+S 转为「另存为」，
    // 不再写死到相对 cwd 的 project.gal.json（旧做法会把文件散落到运行目录）。
    if (project_path_.empty()) {
        save_project_as_dialog();
        status_message_ = "请选择保存位置（当前工程尚未保存过）";
        log_console(status_message_);
        return;
    }
    do_save_project_to(project_path_);
}

void EditorApp::enter_game(const std::string& scene_id, const std::string& node_id) {
    if (game_mode_) exit_game();
    runner_ = std::make_unique<game::StoryRunner>(project_);

    bool started = false;
    if (!scene_id.empty() && !node_id.empty()) {
        started = runner_->restore(scene_id, node_id, 0, project_.initial_variables);
        if (!started) log_console("指定节点不存在，改为从入口开始");
    }
    if (!started) started = runner_->start();
    if (!started) {
        status_message_ = "启动失败：入口场景或节点缺失";
        log_console(status_message_);
        runner_.reset();
        return;
    }

    stage_.set_state(&runner_->state());
    stage_.set_theme(&context_.theme);
    // 文字速度 / 自动播放间隔 / 音量统一由设置驱动，不再写死 45。
    apply_settings();
    // 新 runner 的 line_serial 从 0 重新计数，旧值可能恰好相等，
    // 会让首句不被计入已读——这里必须清零。
    marked_serial_ = 0;
    // 清空后第一帧 update 就会写一次自动存档：进游戏立刻有档次可读。
    last_auto_node_.clear();
    game_mode_ = true;
    status_message_ = "运行中 · 点击推进 · Esc 返回";
    log_console("游戏开始：" + runner_->node_title());
}

void EditorApp::exit_game() {
    game_mode_ = false;
    hud_skip_ = false;
    stage_.set_auto_mode(false);
    stage_.set_hud_hidden(false);
    stage_.set_locked(false); // 锁定只属于本局，退出必须复位
    // 全部清掉：只清存档会让"上一局开着回看/设置/记录"带到下一局开场的画面上。
    close_overlays();
    // 必须显式停止各通道：consume({}) 是空操作，BGM 会继续播放
    audio_.stop("bgm");
    audio_.stop("sfx");
    audio_.stop("voice");
    runner_.reset();
    stage_.set_state(nullptr);
    // 本次会话读过的内容并入持久化标记，下次启动才能被「跳过已读」识别。
    persist_read_marks();
    status_message_ = "已返回编辑器";
}

// 截图冒烟捕获：由 post_render_hook 在「帧已画到 back buffer、swap 之前」调用。
// 读 GL 默认 framebuffer（此刻是本帧完整画面：背景+立绘+雪/雨+滤镜+UI），翻转行序后
// 编码 PNG 落盘。预热门控分两层：
//   ① 帧计数 screenshot_frame_：编辑态 editor_time_ 不前进（只在 update_game 累加），若只看
//      时间会在第一帧就抓到「停靠布局还没建立」的空画布。先等 kMinUiFrames 帧，让 ImGui
//      停靠/面板/节点图都画出来。
//   ② 演出时钟 editor_time_（仅游戏态有效）：等雪/雨铺满（粒子 start_delay 错开出生），
//      再抓「全面铺开」的观感帧。与播放器一致。
void EditorApp::capture_frame_png() {
    if (screenshot_path_.empty() || screenshot_done_) return;
    ++screenshot_frame_;
    constexpr int kMinUiFrames = 30;   // 停靠布局建立所需的兜底帧数（~0.5s@60fps）
    if (screenshot_frame_ < kMinUiFrames) return;
    if (editor_time_ < screenshot_warmup_) return;

    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int w = viewport[2], h = viewport[3];
    if (w <= 0 || h <= 0) return;

    // GL_PACK_ALIGNMENT 默认 4；RGBA 每行 w*4 字节恒为 4 的倍数，无需改对齐。
    std::vector<std::uint8_t> px(static_cast<std::size_t>(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    // 翻转行序：GL 第 0 行是屏幕最底 -> PNG 第 0 行应是屏幕最顶。
    std::vector<std::uint8_t> flipped(px.size());
    const std::size_t row = static_cast<std::size_t>(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(flipped.data() + static_cast<std::size_t>(y) * row,
                    px.data() + static_cast<std::size_t>(h - 1 - y) * row, row);
    }

    if (png::write_png(screenshot_path_, w, h, flipped)) {
        screenshot_done_ = true;
        SDL_Log("[编辑器截图] 已保存 %s (%dx%d)", screenshot_path_.c_str(), w, h);
    } else {
        SDL_Log("[编辑器截图] 写 PNG 失败: %s", screenshot_path_.c_str());
    }
}

void EditorApp::update_game(float dt) {
    // 演出确定性时钟：进游戏态后累加，供截图预热门控（GAL_EDITOR_WARMUP）。暂停/菜单即停。
    editor_time_ += std::min(dt, 0.1f);
    if (runner_ == nullptr) return;
    // 与播放器一致：覆盖层打开时冻结演出，避免自动播放继续推进。
    if (save_overlay_ || backlog_overlay_ || settings_overlay_ || record_overlay_) return;
    stage_.update(dt);
    game::mark_stage_line(*runner_, read_marks_, &marked_serial_);
    read_marks_.mark_progress(
        game::ReadMarkStore::progress_key(runner_->scene_id(), runner_->node_id()));

    // 跳过已读：按住 Ctrl（或功能栏「跳过」常开）连续越过已读内容。
    stage_.set_skip_active(skip_held_ || hud_skip_);
    if (skip_held_ || hud_skip_) {
        game::skip_read_lines(stage_, *runner_, settings_, read_marks_, &marked_serial_);
    }

    // Wait 指令：递减剩余时间，到 0 自动越向下一条指令
    if (runner_->state().wait_remaining_ms > 0.0) {
        const bool still_waiting = runner_->tick_wait(static_cast<double>(dt) * 1000.0);
        stage_.set_state(&runner_->state());
        if (still_waiting) return; // 等待期间不响应其它推进
    }

    // 自动播放/点击产生的推进请求
    game::drain_stage_request(stage_, *runner_);

    // 消费音频指令
    auto commands = runner_->drain_audio_commands();
    if (!commands.empty()) audio_.consume(commands, resources_);

    // 自动存档：节点一变就覆盖槽位 0，与播放器同一套逻辑（save_runner.h）。
    std::string auto_save_error;
    game::auto_save_on_node_change(saves_, project_.name, *runner_, &last_auto_node_,
                                   &auto_save_error);
    if (!auto_save_error.empty()) log_console("自动存档失败: " + auto_save_error);

    if (runner_->state().finished && status_message_.find("结束") == std::string::npos) {
        status_message_ = "剧情结束 · Esc 返回编辑器";
        log_console("剧情播放完毕");
    }
}

void EditorApp::draw_game() {
    if (runner_ == nullptr) return;

    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##gal_game", nullptr, flags);
    ImGui::PopStyleVar();

    stage_.draw();

    // 点击推进：把屏幕坐标转成窗口局部坐标交给 RuntimeStage。
    // 存档界面打开时不响应舞台点击，否则点"读取"会顺带推进一句对白。
    const ImGuiIO& io = ImGui::GetIO();
    // 任何一个覆盖层打开都不应把点击喂给舞台：否则点回看/设置里的控件会顺带推进一句对白。
    const bool overlay_open =
        save_overlay_ || backlog_overlay_ || settings_overlay_ || record_overlay_;
    // 先取标题：点功能栏的「标题」会走 exit_game() -> runner_.reset()，
    // 再解引用就是空指针（这条路径以前只在"点 HUD 退出"时才会踩到）。
    const std::string node_title = runner_ != nullptr ? runner_->node_title() : std::string();
    if (!overlay_open && io.MouseClicked[ImGuiMouseButton_Left]) {
        const ImVec2 window_pos = ImGui::GetWindowPos();
        const ImVec2 local(io.MousePos.x - window_pos.x, io.MousePos.y - window_pos.y);
        if (stage_.click_hud(local)) {
            // 功能栏点击已被消费，不再推进对白
        } else if (stage_.handle_click(local)) {
            game::drain_stage_request(stage_, *runner_);
        }
    }

    // 顶部状态条：先画一条半透明暗色底板，再写白字。
    // 之前用 TextDisabled（灰字）直接压在舞台顶、无任何底板，明亮教室背景上几乎看不清。
    // 这里用窗口 drawList 画一条从上到下渐隐的暗色条（顶 alpha 150 -> 底 0），
    // 让白字在任意背景（明亮/昏暗）上都满足可读对比度；条高随状态文字一行，圆角 0 铺满宽度。
    {
        const ImVec2 bar_min(ImGui::GetWindowPos().x, ImGui::GetWindowPos().y);
        ImDrawList* bar_dl = ImGui::GetWindowDrawList();
        const float bar_font = ImGui::GetFontSize();
        const float bar_h = bar_font + 16.0f; // 上下各留 8px 呼吸
        const ImVec2 bar_max(bar_min.x + ImGui::GetWindowWidth(), bar_min.y + bar_h);
        const ImU32 bar_top = IM_COL32(0, 0, 0, 150);
        const ImU32 bar_bot = IM_COL32(0, 0, 0, 0);
        bar_dl->AddRectFilledMultiColor(bar_min, bar_max, bar_top, bar_top, bar_bot, bar_bot);
        ImGui::SetCursorScreenPos(ImVec2(bar_min.x + 12.0f, bar_min.y + 8.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(255, 255, 255, 235));
        ImGui::Text("%s  |  %s  |  Tab 存档 · H 回看 · F1 设置 · 按住 Ctrl 跳过",
                    node_title.c_str(), status_message_.c_str());
        ImGui::PopStyleColor();
        ImGui::Dummy(ImVec2(1.0f, bar_h));
    }

    ImGui::End();

    if (save_overlay_) draw_save_overlay();
    if (backlog_overlay_) draw_backlog_overlay();
    if (settings_overlay_) draw_settings_overlay();
    if (record_overlay_) draw_record_overlay();
    if (pending_page_ != game::PageMenu::None) {
        const game::PageMenu action = pending_page_;
        pending_page_ = game::PageMenu::None;
        apply_page_menu(action);
    }
}

void EditorApp::draw_save_overlay() {
    if (!game::begin_save_window(&save_overlay_, "存档", theme_.theme(), &project_.ui)) return;

    // 网格本体是共享组件：播放器用的是同一份代码，避免两端漂移。
    game::SaveGridCallbacks callbacks;
    callbacks.on_save = [this](int slot) { save_game(slot); };
    callbacks.on_load = [this](int slot) {
        // 读档失败时保留存档页，让玩家能换槽位重试（与播放器同一语义）。
        if (load_game(slot)) save_overlay_ = false;
    };
    callbacks.on_delete = [this](int slot) {
        std::string remove_error;
        if (!saves_.remove(slot, &remove_error)) {
            log_console("删除槽位失败: " + remove_error);
        }
    };
    game::draw_save_grid(saves_, resources_, textures_, callbacks, game::kManualSlotCount,
                         &save_sort_, theme_.theme(), &project_.ui, project_.name);

    game::end_save_window(&save_overlay_, "Tab 开关此界面", &save_sort_, theme_.theme(),
                          &project_.ui,
                          [this](game::PageMenu action) { handle_page_menu(action); });
}

void EditorApp::save_game(int slot) {
    if (runner_ == nullptr) return;
    const std::string error = game::save_runner_to_slot(saves_, slot, project_.name, *runner_);
    status_message_ = error.empty() ? ("已存档到槽位 " + std::to_string(slot))
                                    : ("存档失败: " + error);
    log_console(status_message_);
}

bool EditorApp::load_game(int slot) {
    if (runner_ == nullptr) runner_ = std::make_unique<game::StoryRunner>(project_);
    const std::string error = game::load_runner_from_slot(saves_, slot, *runner_, project_.name);
    if (!error.empty()) {
        status_message_ = "读档失败: " + error;
        log_console(status_message_);
        return false;
    }
    stage_.set_state(&runner_->state());
    marked_serial_ = 0; // restore 后 line_serial 重新计数，旧的去重值会误伤首句
    // 读档后自动存档对齐到该节点，否则下一帧会立刻覆盖自动档。
    last_auto_node_ = runner_->node_id();
    status_message_ = "已读档自槽位 " + std::to_string(slot);
    log_console(status_message_);
    return true;
}

void EditorApp::run() {
    if (!host_.ready()) return;

    // ★ 截图冒烟：GAL_EDITOR_AUTORUN=1 时进游戏态（面板/资源根已就绪），免手点 F5。
    if (autorun_pending_) {
        autorun_pending_ = false;
        enter_game();
    }

    bool running = true;
    SDL_Event event;
    while (running) {
        const float now = static_cast<float>(SDL_GetTicks()) / 1000.0f;
        const float dt = last_frame_time_ == 0.0f ? 1.0f / 60.0f : (now - last_frame_time_);
        last_frame_time_ = now;

        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            if (event.type == SDL_EVENT_QUIT) running = false;
            if (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;

            // 游戏模式下滚轮上滑 = 打开回看（与播放器一致）。
            if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.y > 0.0f && game_mode_ &&
                !stage_.hud_hidden() && !save_overlay_ && !settings_overlay_ &&
                !record_overlay_ && !backlog_overlay_) {
                backlog_overlay_ = true;
            }

            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat && game_mode_ &&
                stage_.hud_hidden()) {
                if (event.key.key == SDLK_ESCAPE) stage_.set_hud_hidden(false);
                continue;
            }

            if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
                const SDL_Keycode key = event.key.key;
                const bool ctrl = (event.key.mod & SDL_KMOD_CTRL) != 0;
                const bool shift = (event.key.mod & SDL_KMOD_SHIFT) != 0;
                // 正在输入文本时不抢键：否则在输入框里打 "s" 会触发保存、Delete 会删节点。
                const bool typing = ImGui::GetIO().WantTextInput;

                if (key == SDLK_F5 && !game_mode_) {
                    enter_game();
                } else if (key == SDLK_F6 && !game_mode_) {
                    const ir::Scene* scene = core::active_scene(project_, context_);
                    const ir::Node* node = core::selected_node(project_, context_);
                    if (scene != nullptr && node != nullptr) run_from_node(scene->id, node->id);
                } else if (key == SDLK_ESCAPE && game_mode_) {
                    // 覆盖层打开时 Esc 应该"关窗口"，而不是直接结束整局游戏。
                    if (save_overlay_ || backlog_overlay_ || settings_overlay_ || record_overlay_) {
                        close_overlays();
                    } else {
                        exit_game();
                    }
                } else if (key == SDLK_TAB && game_mode_) {
                    // 四个覆盖层互斥：同时开两个会互相遮挡，且点击语义会打架。
                    const bool open = !save_overlay_;
                    close_overlays();
                    game::set_save_load_mode(false);
                    save_overlay_ = open;
                } else if (key == SDLK_H && game_mode_) {
                    const bool open = !backlog_overlay_;
                    close_overlays();
                    backlog_overlay_ = open;
                } else if (key == SDLK_F1 && game_mode_) {
                    // 设置窗口只在游戏模式绘制；编辑模式下响应会留下 overlay=true 的残留状态。
                    const bool open = !settings_overlay_;
                    close_overlays();
                    settings_overlay_ = open;
                } else if (ctrl && key == SDLK_S) {
                    // 游戏模式下 Ctrl 是「跳过已读」，这里不再兼任快存（见菜单注释）。
                    if (!game_mode_) save_project();
                } else if (!game_mode_ && !typing && ctrl && key == SDLK_O) {
                    open_project_dialog();
                } else if (!game_mode_ && !typing && ctrl && key == SDLK_Z) {
                    if (shift) context_.commands.redo(); else context_.commands.undo();
                } else if (!game_mode_ && !typing && ctrl && key == SDLK_Y) {
                    context_.commands.redo();
                } else if (!game_mode_ && !typing && ctrl && key == SDLK_D) {
                    duplicate_selected_node();
                } else if (!game_mode_ && !typing && key == SDLK_DELETE) {
                    delete_selected_node();
                } else if (game_mode_ && runner_ != nullptr &&
                           !save_overlay_ && !backlog_overlay_ && !settings_overlay_ &&
                           !record_overlay_ && !runner_->state().pending_choices.empty()) {
                    // 选项键盘导航（仅在选项出现时生效）
                    if (key == SDLK_UP) {
                        stage_.move_choice_selection(-1);
                    } else if (key == SDLK_DOWN) {
                        stage_.move_choice_selection(1);
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        const int idx = stage_.confirm_choice();
                        if (idx >= 0) {
                            runner_->choose(static_cast<std::size_t>(idx));
                            stage_.set_state(&runner_->state());
                        }
                    }
                } else if (game_mode_ && runner_ != nullptr &&
                           !save_overlay_ && !backlog_overlay_ && !settings_overlay_ &&
                           !record_overlay_ && (key == SDLK_SPACE || key == SDLK_RETURN)) {
                    // 无选项时空格/回车推进对白
                    runner_->advance();
                    stage_.set_state(&runner_->state());
                }
            }
        }

        // 文件对话框是异步的：回调可能在别的线程置好路径标志，这里在主线程消费，
        // 保证加载/另存（会替换 project_、清历史、推进代次）不与渲染/输入并发。
        poll_pending_dialog();

        // 标题栏带当前工程，作者随时能确认自己在编辑哪份文件。
        // 直接用 SDL_SetWindowTitle（SdlImguiHost 属播放器共用的 UI 基础设施，不为编辑器加方法）。
        {
            std::string title = std::string("Galgame Editor — ") + project_.name;
            title += project_path_.empty() ? "  （未保存）" : "  (" + project_path_ + ")";
            if (host_.window() != nullptr) SDL_SetWindowTitle(host_.window(), title.c_str());
        }

        if (theme_.dirty()) theme_.apply(1.0f);
        // 跳过键是「按住」语义：每帧直接读键盘状态，不依赖事件累积。
        const bool* keys = SDL_GetKeyboardState(nullptr);
        skip_held_ = game_mode_ && keys != nullptr
            && (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]);
        audio_.tick(); // 驱动 MP3 BGM 循环续播
        if (game_mode_) update_game(std::min(dt, 0.1f));

        host_.begin_frame();

        if (game_mode_) {
            draw_game();
        } else {
            dock_.draw(context_, [this] { draw_menu_bar(); });
        }

        host_.end_frame(context_.theme.color(gal::ui::ThemeColor::BgApp));

        // ★ 截图冒烟：本帧已在 post_render_hook 落盘（capture_frame_png），退出主循环，
        //   不进交互——供沙箱/CI 端到端确认编辑器预览渲染（背景/立绘是否正常）。
        if (screenshot_done_) break;
    }
}

void EditorApp::shutdown() {
    // 导出是后台线程跑的子进程：析构前必须 join，否则线程还拿着 this 指针
    // 写 export_log_，编辑器一关就是悬空写。脚本通常几秒内结束，这里等它收尾。
    if (export_thread_.joinable()) export_thread_.join();
    runner_.reset();
    // 面板持有 project_/resources_/textures_ 的指针，先于这些成员析构，避免析构顺序踩踏。
    panels_ = panel::PanelRegistry{};
    console_panel_ = nullptr;
    node_graph_ = nullptr;
    validation_ = nullptr;
    node_provider_.reset();

    // 直接关窗口（不按 Esc）时也要落盘已读标记，否则这次读的进度白记。
    persist_read_marks();
    audio_.shutdown();
    host_.destroy();
}

// ---------------------------------------------------------------------------
// 设置与已读标记
// ---------------------------------------------------------------------------

void EditorApp::load_settings() {
    std::string error;
    settings_ = game::GameSettings::load_from_file("saves/settings.json", &error);
    if (!error.empty()) log_console("设置读取: " + error);
}

void EditorApp::apply_settings() {
    settings_.clamp();
    game::apply_settings_to_runtime(settings_, stage_, audio_);
}

void EditorApp::persist_settings() {
    std::string error;
    if (!settings_.save_to_file("saves/settings.json", &error)) {
        log_console("设置保存失败: " + error);
    }
}

void EditorApp::load_read_marks() {
    read_marks_.load("saves/read_marks.json");
}

void EditorApp::persist_read_marks() {
    // 先并入再落盘：会话标记与持久标记分开，跳过判定只认持久集合。
    read_marks_.commit_session();
    if (!read_marks_.persist("saves/read_marks.json")) {
        log_console("已读标记写入失败: saves/read_marks.json");
    }
}

void EditorApp::draw_backlog_overlay() {
    static const std::vector<game::BacklogEntry> empty;
    const std::vector<game::BacklogEntry>& entries =
        runner_ != nullptr ? runner_->backlog() : empty;
    game::draw_backlog_window(&backlog_overlay_, entries, theme_.theme(), &project_.ui, "H 开关");
}

void EditorApp::draw_settings_overlay() {
    game::draw_settings_window(
        &settings_overlay_, settings_, &settings_dirty_, theme_.theme(), &project_.ui,
        [this] { apply_settings(); gal::game::apply_window_mode(host_.window(), settings_); },
        [this] { persist_settings(); }, "F1 开关此界面",
        [this](game::PageMenu action) { handle_page_menu(action); });
}

void EditorApp::draw_record_overlay() {
    int completion = 0;
    const std::vector<game::RecordRow> rows = record_rows(&completion);
    game::draw_record_page(&record_overlay_, rows, completion, theme_.theme(), &project_.ui,
                           [this](game::PageMenu action) { handle_page_menu(action); });
}

void EditorApp::close_overlays() {
    save_overlay_ = false;
    settings_overlay_ = false;
    backlog_overlay_ = false;
    record_overlay_ = false;
}

void EditorApp::handle_page_menu(game::PageMenu action) { pending_page_ = action; }

void EditorApp::apply_page_menu(game::PageMenu action) {
    switch (action) {
        case game::PageMenu::Save:
        case game::PageMenu::Load:
            if (runner_ == nullptr) break; // 没进入运行态时没有可存的进度
            close_overlays();
            game::set_save_load_mode(action == game::PageMenu::Load);
            save_overlay_ = true;
            break;
        case game::PageMenu::Config:
            close_overlays();
            settings_overlay_ = true;
            break;
        case game::PageMenu::Record:
            close_overlays();
            game::set_record_scroll(0);
            record_overlay_ = true;
            break;
        case game::PageMenu::Title:
            // 编辑器没有标题画面：与 Esc 菜单的「返回编辑器」同义。
            close_overlays();
            exit_game();
            break;
        case game::PageMenu::Quit: {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
            break;
        }
        default:
            break;
    }
}

std::vector<game::RecordRow> EditorApp::record_rows(int* completion_percent) const {
    std::vector<game::RecordRow> rows;
    rows.reserve(project_.scenes.size());
    int visited = 0;
    for (const ir::Scene& scene : project_.scenes) {
        const std::string scene_title = scene.title.empty() ? scene.id : scene.title;
        for (const ir::Node& node : scene.nodes) {
            const bool seen = read_marks_.progress_seen(
                game::ReadMarkStore::progress_key(scene.id, node.id));
            game::RecordRow row;
            row.no = static_cast<int>(rows.size()) + 1;
            const std::string node_title = node.title.empty() ? node.id : node.title;
            row.title = project_.scenes.size() > 1 ? scene_title + " · " + node_title
                                                   : node_title;
            row.detail = seen ? "已到达" : "未到达";
            row.unlocked = seen;
            if (seen) ++visited;
            rows.push_back(std::move(row));
        }
    }
    if (completion_percent != nullptr) {
        *completion_percent = rows.empty()
                                  ? 0
                                  : static_cast<int>(visited * 100 / static_cast<int>(rows.size()));
    }
    return rows;
}

} // namespace gal::editor::app
