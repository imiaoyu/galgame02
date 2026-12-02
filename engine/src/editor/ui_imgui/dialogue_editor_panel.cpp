#include "gal/editor/ui_imgui/dialogue_editor_panel.h"

#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/ui_imgui/widgets.h"

#include "gal/util/action_meta.h"
#include "gal/util/color_util.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <utility>

namespace gal::editor::ui_imgui {
namespace {

ImU32 to_imgui_color(std::uint32_t rgba) {
    return gal::util::theme_to_imcol32(rgba);
}

// 类型标签小圆点：颜色来自 action_meta 单一表，不再单独维护 switch。
ImU32 type_color(gal::ir::ActionType type) {
    const int hex = gal::ir::action_meta(type).color_hex;
    return gal::util::rgb_to_imcol32((hex >> 16) & 0xFF,
                                     (hex >> 8) & 0xFF,
                                     hex & 0xFF,
                                     255);
}

// 节点引用下拉：替代"手打 node_03"——写错一个字符就是一条悬空引用，
// 而校验器只能事后报警，不如从源头只允许选合法节点。
// 返回是否发生了修改。
// width_override < 0 时占满整行（默认）；选项行的目标下拉要给同一行的 × 按钮留位，
// 传 -(按钮宽+间距)，否则 × 被推出右边界点不到（审查 P1-7）。
bool node_ref_combo(const char* id, const gal::ir::Scene& scene, std::string* value,
                    float width_override = -1.0f) {
    bool changed = false;

    std::string preview = "（未设置）";
    for (const gal::ir::Node& node : scene.nodes) {
        if (node.id == *value) {
            preview = node.title + " (" + node.id + ")";
            break;
        }
    }
    if (!value->empty() && preview == "（未设置）") {
        preview = *value + "（不存在）";
    }

    ImGui::SetNextItemWidth(width_override);
    if (ImGui::BeginCombo(id, preview.c_str())) {
        if (ImGui::Selectable("（未设置）", value->empty())) {
            value->clear();
            changed = true;
        }
        for (const gal::ir::Node& node : scene.nodes) {
            const bool selected = (*value == node.id);
            // 标题可能重复，用 ##id 保证 ImGui ID 唯一。
            const std::string label = node.title + "##" + node.id;
            if (ImGui::Selectable(label.c_str(), selected)) {
                *value = node.id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// 固定选项下拉（槽位 / 音频通道 / 音频操作）。
bool fixed_combo(const char* id, const char* const* items, int count, std::string* value) {
    int current = -1;
    for (int i = 0; i < count; ++i) {
        if (*value == items[i]) {
            current = i;
            break;
        }
    }
    ImGui::SetNextItemWidth(-1.0f);
    const char* preview = current >= 0 ? items[current] : "（未设置）";
    bool changed = false;
    if (ImGui::BeginCombo(id, preview)) {
        for (int i = 0; i < count; ++i) {
            if (ImGui::Selectable(items[i], current == i)) {
                *value = items[i];
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

// 编辑前值的存放位置见 DialogueEditorPanel::pending_text_ / pending_number_。
// 它们按 ImGui 控件 ID 分开存：同一帧里"点上面的控件"会让下面的控件失焦并提交，
// 单个槽会把 before 张冠李戴（审查 B4）。

} // namespace

DialogueEditorPanel::DialogueEditorPanel(gal::ir::Project* project) : project_(project) {}

void DialogueEditorPanel::clear_pending(const std::string& scope) {
    if (scope == pending_scope_) return;
    pending_text_.clear();
    pending_number_.clear();
    pending_scope_ = scope;
}

bool DialogueEditorPanel::draw_action(core::AppContext& context, gal::ir::Scene& scene,
                                      gal::ir::Node& node, std::size_t index, bool alternate) {
    gal::ir::Action& action = node.actions[index];

    // 交替底色：只作用于本行控件的 FrameBg，不改全局主题。
    const ImU32 row_bg = to_imgui_color(context.theme.color(
        alternate ? gal::ui::ThemeColor::BgSurface : gal::ui::ThemeColor::BgRaised));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, row_bg);
    // 控件 ID 必须带节点身份：只按 action 序号做 PushID 时，不同节点的同一序号
    // 会命中同一个 ImGui 编辑缓冲，切节点后接着输入会把 A 的文本写进 B（审查 B4）。
    ImGui::PushID(node.id.c_str());
    ImGui::PushID(static_cast<int>(index));

    bool move_up = false;
    bool move_down = false;
    bool remove = false;

    // 行头：彩色圆点 + 中文类型名 + 序号 + 右侧 ↑ ↓ ✕
    const ImVec2 row_origin = ImGui::GetCursorScreenPos();
    const float line_h = ImGui::GetTextLineHeight();
    ImGui::GetWindowDrawList()->AddCircleFilled(
        ImVec2(row_origin.x + 4.0f, row_origin.y + line_h * 0.5f), 4.0f, type_color(action.type));
    ImGui::SetCursorScreenPos(ImVec2(row_origin.x + 14.0f, row_origin.y));
    ImGui::TextUnformatted(gal::ir::action_meta(action.type).label_zh);
    ImGui::SameLine();
    ImGui::TextDisabled("#%zu", index + 1);

    const float btn_w = line_h + 4.0f;
    const float buttons_w = btn_w * 3.0f + ImGui::GetStyle().ItemSpacing.x * 2.0f;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX(),
                             ImGui::GetWindowContentRegionMax().x - buttons_w));
    if (ImGui::Button("↑", ImVec2(btn_w, 0.0f))) move_up = true;
    ImGui::SameLine();
    if (ImGui::Button("↓", ImVec2(btn_w, 0.0f))) move_down = true;
    ImGui::SameLine();
    if (ImGui::Button("×", ImVec2(btn_w, 0.0f))) remove = true;

    char id_buf[96];
    const auto uid = [&](const char* name) -> const char* {
        std::snprintf(id_buf, sizeof(id_buf), "##%s_%zu", name, index);
        return id_buf;
    };

    Ui ui(context.theme);

    // 把「已经直接写进 IR 的值」转成一条可撤销命令：
    // 先回滚到编辑前的值，再让命令统一写入最终值——命令因此能捕获正确的 old_value。
    const auto commit = [&](core::ActionField field, const std::string& before,
                            std::string* value) {
        const std::string after = *value;
        if (after == before) return;
        *value = before;
        context.commands.dispatch(std::make_unique<core::SetActionFieldCommand>(
            &scene, node.id, index, field, after));
    };

    // 选项字段同款：选项不是独立 IR 实体，用 action_index + choice_index 定位。
    const auto commit_choice = [&](std::size_t choice_index, core::ChoiceField field,
                                   const std::string& before, std::string* value) {
        const std::string after = *value;
        if (after == before) return;
        *value = before;
        context.commands.dispatch(std::make_unique<core::SetChoiceFieldCommand>(
            &scene, node.id, index, choice_index, field, after));
    };

    // 单行文本：编辑过程实时写 IR（不卡输入），失焦时才落一条命令。
    // 注意两个判定必须拆开：输入返回 true 与「失焦且改过」永远不在同一帧成立。
    const auto row_text = [&](const char* label, const char* id, core::ActionField field,
                              std::string* value) {
        ui.property_label(label);
        const std::string before = *value;
        ImGui::InputText(uid(id), value);
        const ImGuiID item_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_text_[item_id] = before;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            const auto it = pending_text_.find(item_id);
            if (it != pending_text_.end()) {
                commit(field, it->second, value);
                pending_text_.erase(it);
            }
        }
    };
    // 多行文本：同上，用于对白正文。
    const auto row_multiline = [&](const char* label, const char* id, core::ActionField field,
                                   std::string* value, float height) {
        ui.property_label(label);
        const std::string before = *value;
        ImGui::InputTextMultiline(uid(id), value, ImVec2(-1.0f, height));
        const ImGuiID item_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_text_[item_id] = before;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            const auto it = pending_text_.find(item_id);
            if (it != pending_text_.end()) {
                commit(field, it->second, value);
                pending_text_.erase(it);
            }
        }
    };
    // 数值输入（fade_ms / duration_ms）：时序与文本一致，失焦时回滚并派发命令。
    // 若不做回滚，命令会在 UI 已经写好的值上捕获 old_value，撤销就成了空操作。
    const auto row_number = [&](const char* label, const char* id, core::NumberField field,
                                double* value, const char* tooltip) {
        ui.property_label(label);
        const double before = *value;
        ImGui::InputDouble(uid(id), value, 0.0, 0.0, "%.0f");
        if (tooltip != nullptr && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", tooltip);
        const ImGuiID item_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_number_[item_id] = before;
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            const auto it = pending_number_.find(item_id);
            if (it != pending_number_.end()) {
                const double after = *value;
                if (after != it->second) {
                    *value = it->second;
                    context.commands.dispatch(std::make_unique<core::SetActionNumberCommand>(
                        &scene, node.id, index, field, after));
                }
                pending_number_.erase(it);
            }
        }
    };
    // 节点引用下拉：选择是原子动作，选完立刻提交。
    const auto row_ref = [&](const char* label, const char* id, core::ActionField field,
                             std::string* value) {
        ui.property_label(label);
        const std::string before = *value;
        if (node_ref_combo(uid(id), scene, value)) commit(field, before, value);
    };
    // 固定枚举下拉（槽位 / 通道 / 操作）。
    const auto row_combo = [&](const char* label, const char* id, const char* const* items,
                               int count, core::ActionField field, std::string* value) {
        ui.property_label(label);
        const std::string before = *value;
        if (fixed_combo(uid(id), items, count, value)) commit(field, before, value);
    };
    // 资源引用字段（背景/立绘/音频的 resource_id）：拖拽赋值 + 缩略图 + 缺失提示。
    // asset_ref_field 自绘标签（不在此处再 property_label，避免双重标签）。
    // 它返回 true 只发生在「拖拽赋值」或「失焦编辑」那一帧，按 before/after 直接 commit
    // 一次即可，无需文本输入那样的 pending 缓冲。
    // 注意：不能用 uid() 取 id——它返回的是共享的 id_buf，多次调用会互相覆盖；
    // 这里在本地拼一个稳定 id 串。
    const auto row_asset = [&](const char* label, const char* id, core::ActionField field,
                               std::string* value) {
        const std::string before = *value;
        const std::string field_id =
            std::string("##") + id + "_" + std::to_string(index);
        if (asset_ref_field(label, value, *project_, thumbnail_, field_id.c_str())) {
            commit(field, before, value);
        }
    };

    // 说话人下拉：候选来自工程角色表（Project::characters）的显示名，选中即写入 speaker。
    // speaker 存的是显示名（运行时直接当姓名渲染），因此这里写 name 而不是 id，语义不变。
    // 兜底：保留「旁白 / 无」清空，以及「手动输入…」弹窗填临时说话人——
    // 角色表为空、或要写一个没建档的临时角色时依然可用。
    const auto row_speaker = [&](const char* label, const char* id, core::ActionField field,
                                 std::string* value) {
        ui.property_label(label);
        const std::string before = *value;
        ImGui::PushID(id);

        // 候选 = 工程角色名，去重保序（speaker_options 已保证）。当前值若是自由文本
        //（不在角色表里），保留为第一项，避免"手填的临时说话人"在下拉里凭空消失。
        std::vector<std::string> options = gal::ir::speaker_options(*project_);
        const bool custom = !value->empty()
            && std::find(options.begin(), options.end(), *value) == options.end();
        if (custom) options.insert(options.begin(), *value);

        const std::string preview = value->empty() ? std::string("（旁白 / 无）") : *value;
        bool want_manual = false;
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##speaker_combo", preview.c_str())) {
            if (ImGui::Selectable("（旁白 / 无）", value->empty())) *value = "";
            for (const std::string& o : options) {
                if (o.empty()) continue;
                const bool selected = (*value == o);
                // 自由文本（非角色）项加个标记，与建档角色区分开。
                const std::string item = (custom && o == *value) ? (o + "（自定义）") : o;
                if (ImGui::Selectable(item.c_str(), selected)) *value = o;
            }
            ImGui::Separator();
            if (ImGui::Selectable("手动输入…")) want_manual = true;
            ImGui::EndCombo();
        }

        // 弹窗放在 combo 之外、仍在 PushID(id) 作用域内，保证 OpenPopup/BeginPopupModal
        // 的 id 一致（在 combo 内部直接 OpenPopup 会因 id 栈不同而对不上）。
        if (want_manual) {
            manual_speaker_buf_ = *value;
            manual_speaker_open_ = true;
            ImGui::OpenPopup("手动说话人");
        }
        if (manual_speaker_open_) {
            ImGui::SetNextWindowSize(ImVec2(340.0f, 0.0f));
            if (ImGui::BeginPopupModal("手动说话人", &manual_speaker_open_,
                                       ImGuiWindowFlags_AlwaysAutoResize)) {
                ImGui::TextDisabled("填一个临时说话人（不在角色表里也会保留显示）：");
                ImGui::SetNextItemWidth(-1.0f);
                ImGui::InputText("##manual_speaker_input", &manual_speaker_buf_);
                ImGui::SetItemDefaultFocus();
                if (ImGui::Button("确定")) {
                    *value = manual_speaker_buf_;
                    manual_speaker_open_ = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::SameLine();
                if (ImGui::Button("取消")) {
                    manual_speaker_open_ = false;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
        }

        // 下拉/弹窗都是原子动作，选完立刻提交：先回滚到 before，再由 commit 派发命令。
        if (*value != before) commit(field, before, value);
        ImGui::PopID();
    };

    switch (action.type) {
        case gal::ir::ActionType::Say:
            // 说话人改为从工程角色表生成的下拉（可手动输入兜底），不再是纯手打文本。
            row_speaker("说话人", "speaker", core::ActionField::Speaker, &action.speaker);
            row_multiline("对白", "text", core::ActionField::Text, &action.text, 60.0f);
            // 语音缺失时运行时静默跳过，因此这里只做普通文本字段（不校验存在性）。
            row_text("语音", "voice", core::ActionField::Voice, &action.voice);
            break;

        case gal::ir::ActionType::Choice: {
            std::size_t c = 0;
            while (c < action.choices.size()) {
                ImGui::PushID(static_cast<int>(c));
                gal::ir::Choice& choice = action.choices[c];
                ui.property_label("选项 " + std::to_string(c + 1));
                // 选项文本与行文本同一套时序：激活记旧值，失焦提交一条 SetChoiceFieldCommand。
                const std::string text_before = choice.text;
                ImGui::InputText("##text", &choice.text);
                const ImGuiID item_id = ImGui::GetItemID();
                if (ImGui::IsItemActivated()) pending_text_[item_id] = text_before;
                if (ImGui::IsItemDeactivatedAfterEdit()) {
                    const auto it = pending_text_.find(item_id);
                    if (it != pending_text_.end()) {
                        commit_choice(c, core::ChoiceField::Text, it->second, &choice.text);
                        pending_text_.erase(it);
                    }
                }
                ui.property_label("  └ 目标");
                // 下拉是原子动作，选完立刻提交：先存旧值，再回滚 + 派发（commit_choice 内完成）。
                // 宽度给同行的 × 按钮留位：否则下拉占满整行，× 被推出右边界点不到，
                // 选项无法删除（审查 P1-7）。
                const std::string target_before = choice.target_node;
                if (node_ref_combo("##target", scene, &choice.target_node,
                                   -(20.0f + ImGui::GetStyle().ItemSpacing.x))) {
                    commit_choice(c, core::ChoiceField::TargetNode, target_before,
                                  &choice.target_node);
                }
                ImGui::SameLine();
                if (ImGui::Button("×", ImVec2(20.0f, 0.0f))) {
                    // 删除经命令：被删项由命令自己保存，undo 才能连文本带目标一起插回。
                    if (context.commands.dispatch(
                            std::make_unique<core::RemoveChoiceCommand>(&scene, node.id, index, c))) {
                        ImGui::PopID();
                        continue; // 不递增 c：下一个元素移到当前位置
                    }
                }
                ImGui::PopID();
                ++c;
            }
            if (ImGui::Button("+ 选项")) {
                context.commands.dispatch(
                    std::make_unique<core::AddChoiceCommand>(&scene, node.id, index));
            }
            break;
        }

        case gal::ir::ActionType::Jump:
            row_ref("目标节点", "target_node", core::ActionField::TargetNode, &action.target_node);
            break;

        case gal::ir::ActionType::Condition:
            row_text("条件表达式", "expression", core::ActionField::Expression, &action.expression);
            row_ref("真 → 节点", "true_node", core::ActionField::TrueNode, &action.true_node);
            row_ref("假 → 节点", "false_node", core::ActionField::FalseNode, &action.false_node);
            break;

        case gal::ir::ActionType::SetVariable:
            row_text("变量名", "variable_name", core::ActionField::VariableName,
                     &action.variable_name);
            row_text("变量值", "variable_value", core::ActionField::VariableValue,
                     &action.variable_value);
            break;

        case gal::ir::ActionType::Background:
            row_asset("背景资源 id", "resource_id", core::ActionField::ResourceId,
                      &action.resource_id);
            break;

        case gal::ir::ActionType::Sprite: {
            static const char* const kSlots[] = {"left", "center", "right"};
            row_combo("槽位", "slot", kSlots, 3, core::ActionField::Slot, &action.slot);
            row_asset("立绘资源 id", "resource_id", core::ActionField::ResourceId,
                      &action.resource_id);
            row_number("淡入淡出 (ms)", "fade_ms", core::NumberField::FadeMs, &action.fade_ms,
                       "0 = 瞬时切换；>0 时运行时做 crossfade（表情差分靠它）");
            break;
        }

        case gal::ir::ActionType::Audio: {
            static const char* const kChannels[] = {"bgm", "sfx", "voice"};
            static const char* const kOps[] = {"play", "stop", "pause"};
            row_combo("通道", "audio_channel", kChannels, 3, core::ActionField::AudioChannel,
                      &action.audio_channel);
            row_combo("操作", "audio_op", kOps, 3, core::ActionField::AudioOp, &action.audio_op);
            row_asset("音频资源 id", "resource_id", core::ActionField::ResourceId,
                      &action.resource_id);
            break;
        }

        case gal::ir::ActionType::Wait:
            row_number("等待时长 (ms)", "duration_ms", core::NumberField::DurationMs,
                       &action.duration_ms, nullptr);
            break;

        case gal::ir::ActionType::End:
            ImGui::TextDisabled("（无参数：运行到此处结束本节点）");
            break;
    }

    // 排序放在字段绘制之后：本帧的控件已经绑定完毕，此时改 vector 不会错位。
    // 用 MoveActionCommand 而不是 swap，Ctrl+Z 才能精确还原顺序。
    if (move_up && index > 0) {
        context.commands.dispatch(
            std::make_unique<core::MoveActionCommand>(&scene, node.id, index, index - 1));
    }
    if (move_down && index + 1 < node.actions.size()) {
        context.commands.dispatch(
            std::make_unique<core::MoveActionCommand>(&scene, node.id, index, index + 1));
    }

    ImGui::PopID();
    ImGui::PopID();
    ImGui::PopStyleColor();
    return remove;
}

void DialogueEditorPanel::draw(core::AppContext& context) {
    Ui ui(context.theme);

    if (project_ == nullptr) {
        ui.text_disabled("未载入工程：剧情编辑为空");
        return;
    }
    gal::ir::Scene* scene = core::active_scene(*project_, context);
    if (scene == nullptr) {
        ui.text_disabled("未载入工程：剧情编辑为空");
        return;
    }
    // 切场景/切节点/换工程后，上一处控件的 before 已经无意义。
    clear_pending(scene->id + "/" + std::to_string(context.selection.active()) + "/" +
                  std::to_string(context.project_generation));

    core::EntityId selected = context.selection.active();
    if (selected == core::kInvalidEntity && !context.selection.empty()) {
        selected = context.selection.ids().front();
    }
    if (selected == core::kInvalidEntity) {
        ui.text_secondary("未选中节点：请在节点图中单击节点");
        return;
    }

    std::size_t node_index = 0;
    if (!core::entity_to_node_index(selected, &node_index) || node_index >= scene->nodes.size()) {
        ui.text_secondary("选区超出当前场景的节点范围");
        return;
    }

    gal::ir::Node& node = scene->nodes[node_index];
    ui.section("节点 " + std::to_string(node_index + 1) + " · " + node.id);

    ui.property_label("标题");
    const std::string title_before = node.title;
    ImGui::InputText("##node_title", &node.title);
    const ImGuiID title_item = ImGui::GetItemID();
    if (ImGui::IsItemActivated()) pending_text_[title_item] = title_before;
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        const auto it = pending_text_.find(title_item);
        if (it != pending_text_.end()) {
            const std::string after = node.title;
            if (after != it->second) {
                // 与文本行同一套路：先回滚到编辑前，命令 execute 时才能从 IR 捕获到旧标题。
                node.title = it->second;
                context.commands.dispatch(
                    std::make_unique<core::SetNodeTitleCommand>(scene, node.id, after));
            }
            pending_text_.erase(it);
        }
    }

    // 节点入口标记：运行时从场景入口节点开始，改错的入口比改错标题更难发现。
    // 入口是场景级单值（scene->entry_node），走 SetSceneEntryCommand 派发，
    // 这样 Ctrl+Z 能回到旧入口（与工程树里的入口下拉保持一致、都可撤销）。
    if (scene->entry_node == node.id) {
        ImGui::TextColored(ImVec4(0.45f, 0.86f, 0.55f, 1.0f), "★ 场景入口节点");
    } else if (ImGui::Button("设为场景入口")) {
        context.commands.dispatch(std::make_unique<core::SetSceneEntryCommand>(scene, node.id));
    }
    ui.separator();

    ImGui::TextUnformatted(("Action 序列 (" + std::to_string(node.actions.size()) + ")").c_str());

    // 删除改为派发命令：vector 会当场变短，所以不递增 i（后面的元素已前移）。
    for (std::size_t i = 0; i < node.actions.size();) {
        const bool remove = draw_action(context, *scene, node, i, (i % 2u) == 1u);
        if (remove) {
            context.commands.dispatch(
                std::make_unique<core::RemoveActionCommand>(scene, node.id, i));
        } else {
            ++i;
        }
        ImGui::Separator();
    }

    if (ImGui::BeginCombo("##add_action", "+ 添加 Action")) {
        // 直接遍历 action_meta 单一表，不再维护单独的 kAllActionTypes 数组。
        for (const gal::ir::ActionMetaEntry& entry : gal::ir::kActionMeta) {
            if (ImGui::Selectable(entry.label_zh, false)) {
                gal::ir::Action added;
                added.type = entry.type;
                // 插在收口指令之前：否则新指令排在 End/Jump 之后，永远不执行。
                const std::size_t pos = core::action_append_position(node);
                context.commands.dispatch(std::make_unique<core::AppendActionCommand>(
                    scene, node.id, std::move(added), pos));
            }
        }
        ImGui::EndCombo();
    }
}

} // namespace gal::editor::ui_imgui
