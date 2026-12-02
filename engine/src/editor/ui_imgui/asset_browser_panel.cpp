#include "gal/editor/ui_imgui/asset_browser_panel.h"

#include "gal/editor/core/scene_ops.h"
#include "gal/editor/ui_imgui/widgets_asset.h"
#include "gal/util/path_util.h"
#include "gal/util/string_util.h"

#include <SDL3/SDL.h>
#include "imgui.h"
#include "imgui_stdlib.h"

#include <filesystem>
#include <string>
#include <vector>

namespace gal::editor::ui_imgui {
namespace {

constexpr const char* kImageTag = "[图]";
constexpr const char* kAudioTag = "[音]";

// 资源根目录：与 ResourceManager 的默认 root 及工程校验的 asset_root 保持一致。
// 资源表中存的是相对该根目录的路径，如 "image/xxx.png" -> assets/image/xxx.png。
constexpr const char* kAssetRoot = "assets/";

} // namespace

AssetBrowserPanel::AssetBrowserPanel(gal::ir::Project* project,
                                     const game::ResourceManager* resources)
    : project_(project), resources_(resources) {}

void AssetBrowserPanel::set_asset_root(const std::string& root) {
    asset_root_ = root;
}

bool AssetBrowserPanel::matches_filter(const gal::ir::Resource& resource) const {
    if (filter_ == 1 && resource.type != "image") return false;
    if (filter_ == 2 && resource.type != "audio") return false;
    if (missing_only_ && resources_ != nullptr && resources_->exists(resource.id)) return false;
    if (search_.empty()) return true;
    return gal::util::contains_case_insensitive(resource.id, search_)
        || gal::util::contains_case_insensitive(resource.path, search_);
}

void AssetBrowserPanel::apply_to_selected(core::AppContext& context,
                                          const gal::ir::Resource& resource) const {
    gal::ir::Node* node = core::selected_node(*project_, context);
    if (node == nullptr) return;

    gal::ir::Action action;
    if (resource.type == "audio") {
        action.type = gal::ir::ActionType::Audio;
        action.audio_channel = "bgm";
        action.audio_op = "play";
    } else {
        action.type = gal::ir::ActionType::Background;
    }
    action.resource_id = resource.id;

    // 插到"收口指令"之前：直接 append 会排在 End/Jump 后面，运行时永远执行不到。
    const std::size_t pos = core::action_append_position(*node);
    node->actions.insert(node->actions.begin() + static_cast<std::ptrdiff_t>(pos),
                         std::move(action));
}

// ---------------------------------------------------------------------------
// 导入：文件对话框 + 复制 + 命令
// ---------------------------------------------------------------------------

// 文件对话框回调：可能在另一个线程触发，这里只把选中的路径数组搬回对象，
// 绝不能在这里碰 project_ / CommandBus / ImGui（它们都不是线程安全的）。
// filelist 语义见 SDL_dialog.h：NULL=出错，指向 NULL=用户取消，否则是 nullptr 结尾的路径数组。
void SDLCALL AssetBrowserPanel::import_dialog_callback(void* userdata,
                                                       const char* const* filelist, int /*filter*/) {
    auto* result = static_cast<ImportDialogResult*>(userdata);
    if (filelist == nullptr || filelist[0] == nullptr) return; // 取消或出错：不置标志，主线程忽略
    std::vector<std::string> paths;
    for (std::size_t i = 0; filelist[i] != nullptr; ++i) {
        paths.push_back(filelist[i]);
    }
    if (paths.empty()) return;
    result->paths = std::move(paths);
    // ready 必须最后置位（release）：保证主线程看到 ready 时路径已写完。
    result->ready.store(true, std::memory_order_release);
}

void AssetBrowserPanel::open_import_dialog() {
    // 两种文件类型分组，允许一次多选；对话框属异步操作，结果在 poll_import_dialog 消费。
    static constexpr SDL_DialogFileFilter kFilters[ImportDialogResult::kFilterCount] = {
        {"图片 / 音频 (*.png *.jpg *.jpeg *.mp3 *.ogg *.wav)", "png;jpg;jpeg;mp3;ogg;wav"},
        {"全部文件 (*)", "*"},
    };
    import_dialog_.ready.store(false, std::memory_order_release);
    import_dialog_.paths.clear();
    // 取当前键盘焦点窗口作为父窗口；拿不到时传 nullptr，SDL 会退化为非模态对话框。
    SDL_Window* window = SDL_GetKeyboardFocus();
    SDL_ShowOpenFileDialog(&AssetBrowserPanel::import_dialog_callback, &import_dialog_,
                           window, kFilters, ImportDialogResult::kFilterCount, nullptr, true);
}

std::string AssetBrowserPanel::import_copy_to_assets(const std::string& source_path,
                                                     const std::string& type,
                                                     std::string* error) const {
    // 按类型分子目录：image / audio。资源表存相对 assets 根的路径，运行时由
    // ResourceManager(root=asset_root_) 拼回完整路径，与示例工程 "Background image/..." 约定同源。
    const std::string sub = (type == "audio") ? "audio" : "image";
    const std::string base = core::asset_base_name(source_path);
    if (base.empty()) {
        if (error) *error = "无法从路径取出文件名";
        return {};
    }
    const std::string relative = sub + "/" + base;            // 资源表里存的相对路径
    const std::string dest = asset_root_ + relative;           // 磁盘上的完整路径（跟随工程目录）

    std::error_code ec;
    // 中文目录/文件名必须走 u8path 转宽字符，否则 Windows 下按 ACP 解释会失败。
    const std::filesystem::path dest_dir = std::filesystem::u8path(asset_root_ + sub);
    std::filesystem::create_directories(dest_dir, ec);

    const std::filesystem::path src = std::filesystem::u8path(source_path);
    if (!std::filesystem::exists(src, ec)) {
        if (error) *error = "源文件不存在：" + source_path;
        return {};
    }
    // 同名覆盖：作者改了图重新导同名文件是常见操作，覆盖更符合直觉。
    std::filesystem::copy_file(src, std::filesystem::u8path(dest),
                               std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) {
        if (error) *error = "复制失败：" + ec.message();
        return {};
    }
    return relative;
}

void AssetBrowserPanel::poll_import_dialog(core::AppContext& context) {
    if (!import_dialog_.ready.load(std::memory_order_acquire)) return;
    // 先摘下标志再处理：处理途中若再触发同名对话框不会重入
    import_dialog_.ready.store(false, std::memory_order_release);
    std::vector<std::string> paths = std::move(import_dialog_.paths);
    import_dialog_.paths.clear();
    if (paths.empty() || project_ == nullptr) return;

    int ok_count = 0;
    std::string first_error;
    for (const std::string& source : paths) {
        const std::string base = core::asset_base_name(source);
        const std::string type = core::resource_type_from_extension(base);
        if (type.empty()) {
            if (first_error.empty()) first_error = "不支持的文件类型：" + base;
            continue;
        }
        std::string error;
        const std::string relative = import_copy_to_assets(source, type, &error);
        if (relative.empty()) {
            if (first_error.empty()) first_error = error;
            continue;
        }
        gal::ir::Resource resource;
        resource.id = core::make_unique_resource_id(base, *project_);
        resource.path = relative;
        resource.type = type;
        // 走 CommandBus：Ctrl+Z 撤销时移除资源表条目（不删已复制的文件，见命令注释）。
        context.commands.dispatch(
            std::make_unique<core::AddResourceCommand>(project_, std::move(resource)));
        ++ok_count;
    }

    if (ok_count > 0 && first_error.empty()) {
        import_status_error_ = false;
        import_status_ = "已导入 " + std::to_string(ok_count) + " 个资源";
    } else if (ok_count > 0) {
        import_status_error_ = false;
        import_status_ = "已导入 " + std::to_string(ok_count) + " 个，跳过：" + first_error;
    } else {
        import_status_error_ = true;
        import_status_ = first_error.empty() ? "没有可导入的文件" : first_error;
    }
}

void AssetBrowserPanel::draw(core::AppContext& context) {
    if (project_ == nullptr) {
        ImGui::TextDisabled("未载入工程");
        return;
    }

    // 导入入口：创作第一步就是把背景图/立绘/BGM 从磁盘导进来。
    if (ImGui::Button("导入资源…")) {
        open_import_dialog();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("从磁盘选择图片(.png/.jpg/.jpeg)或音频(.mp3/.ogg/.wav)，\n"
                          "复制到工程 assets/ 并加入资源表（Ctrl+Z 可撤销）");
    }
    // 异步对话框：每帧轮询一次，就绪则导入（不阻塞、不重入）。
    poll_import_dialog(context);

    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##asset_search", "搜索资源 id 或路径…", &search_);

    ImGui::SetNextItemWidth(96.0f);
    ImGui::Combo("##asset_filter", &filter_, "全部\0图片\0音频\0");
    ImGui::SameLine();
    ImGui::Checkbox("仅缺失", &missing_only_);

    const gal::ir::Node* target = core::selected_node(*project_, context);
    if (target != nullptr) {
        ImGui::TextDisabled("应用目标：%s（双击资源写入该节点）", target->title.c_str());
    } else {
        ImGui::TextDisabled("先在节点图中选中节点，双击资源即可写入");
    }
    ImGui::Separator();

    if (ImGui::BeginTable("##asset_table", 2,
                          ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV
                              | ImGuiTableFlags_ScrollY)) {
        ImGui::TableSetupColumn("资源", ImGuiTableColumnFlags_WidthStretch, 0.45f);
        ImGui::TableSetupColumn("路径 / 状态", ImGuiTableColumnFlags_WidthStretch, 0.55f);
        ImGui::TableHeadersRow();

        int shown = 0;
        for (const gal::ir::Resource& resource : project_->resources) {
            if (!matches_filter(resource)) continue;
            ++shown;

            const bool available = resources_ == nullptr || resources_->exists(resource.id);
            const char* tag = resource.type == "audio" ? kAudioTag : kImageTag;
            const std::string label = std::string(tag) + " " + resource.id;

            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::PushID(resource.id.c_str());
            if (ImGui::Selectable(label.c_str(), false, ImGuiSelectableFlags_AllowDoubleClick)) {
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    apply_to_selected(context, resource);
                }
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s\n双击应用为%s", resource.path.c_str(),
                                  resource.type == "audio" ? "音频指令" : "背景指令");
            }
            // 拖拽源：把资源 id 作为 payload，供 Inspector / 剧情编辑 / 角色面板的
            // 资源引用字段放置赋值（payload 类型 kResourceDragPayload，内容是 id 字符串）。
            if (ImGui::BeginDragDropSource()) {
                ImGui::SetDragDropPayload(kResourceDragPayload, resource.id.c_str(),
                                          resource.id.size() + 1);
                ImGui::Text("%s", label.c_str()); // 拖拽时跟随鼠标的提示
                ImGui::EndDragDropSource();
            }
            ImGui::PopID();

            ImGui::TableSetColumnIndex(1);
            if (available) {
                ImGui::TextDisabled("%s", resource.path.c_str());
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "缺失 · %s",
                                   resource.path.c_str());
            }
        }

        if (shown == 0) {
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::TextDisabled("没有匹配的资源");
        }
        ImGui::EndTable();
    }

    // 导入结果反馈：让作者确认这批文件是否真的进了资源表。
    if (!import_status_.empty()) {
        if (import_status_error_) {
            ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%s", import_status_.c_str());
        } else {
            ImGui::TextDisabled("%s", import_status_.c_str());
        }
    }

    // 底部统计：一眼看出资源表规模与缺失数量（缺失会让运行时静默降级为占位色块）。
    int missing = 0;
    if (resources_ != nullptr) {
        for (const gal::ir::Resource& resource : project_->resources) {
            if (!resources_->exists(resource.id)) ++missing;
        }
    }
    if (missing > 0) {
        ImGui::TextColored(ImVec4(1.0f, 0.45f, 0.45f, 1.0f), "%d / %zu 个资源文件缺失",
                           missing, project_->resources.size());
    } else {
        ImGui::TextDisabled("%zu 个资源，全部可读", project_->resources.size());
    }
}

} // namespace gal::editor::ui_imgui