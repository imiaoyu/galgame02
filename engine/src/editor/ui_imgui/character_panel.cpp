#include "gal/editor/ui_imgui/character_panel.h"

#include "gal/editor/ui_imgui/widgets.h"
#include "gal/util/color_util.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

namespace gal::editor::ui_imgui {
namespace {

// "#RRGGBB" -> 0..1 的 RGB，供 ColorEdit3 使用。空串/非法串回退为白色，
// 这样"未设颜色"的角色也能正常打开取色器（用户一动就落一个具体颜色）。
void hex_to_rgb(const std::string& hex, float out[3]) {
    out[0] = out[1] = out[2] = 1.0f;
    if (hex.size() != 7 || hex[0] != '#') return;
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    const int r1 = nib(hex[1]), r2 = nib(hex[2]);
    const int g1 = nib(hex[3]), g2 = nib(hex[4]);
    const int b1 = nib(hex[5]), b2 = nib(hex[6]);
    if (r1 < 0 || r2 < 0 || g1 < 0 || g2 < 0 || b1 < 0 || b2 < 0) return;
    out[0] = (r1 * 16 + r2) / 255.0f;
    out[1] = (g1 * 16 + g2) / 255.0f;
    out[2] = (b1 * 16 + b2) / 255.0f;
}

// 0..1 的 RGB -> "#RRGGBB"（小写，与 Theme/UiLayout 的颜色串风格一致）。
std::string rgb_to_hex(float r, float g, float b) {
    auto byte = [](float v) -> int {
        int i = static_cast<int>(v * 255.0f + 0.5f);
        if (i < 0) i = 0;
        if (i > 255) i = 255;
        return i;
    };
    char buf[8];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x", byte(r), byte(g), byte(b));
    return buf;
}

// 生成一个不与现有角色冲突的 id（character_1、character_2 …）。
std::string next_character_id(const gal::ir::Project& project) {
    std::size_t n = project.characters.size() + 1;
    for (;;) {
        const std::string cand = "character_" + std::to_string(n);
        bool dup = false;
        for (const gal::ir::Character& c : project.characters) {
            if (c.id == cand) { dup = true; break; }
        }
        if (!dup) return cand;
        ++n;
    }
}

} // namespace

CharacterPanel::CharacterPanel(gal::ir::Project* project) : project_(project) {}

void CharacterPanel::draw(core::AppContext& context) {
    Ui ui(context.theme);
    if (project_ == nullptr) {
        ui.text_disabled("未载入工程：角色设定为空");
        return;
    }

    // 切工程后下标可能越界（老工程/新工程角色数不同），先收敛。
    if (selected_ >= project_->characters.size()) selected_ = 0;

    ImGui::TextUnformatted(("角色 (" + std::to_string(project_->characters.size()) + ")").c_str());
    ImGui::SameLine();
    if (ImGui::Button("+ 新增角色")) {
        gal::ir::Character c;
        c.id = next_character_id(*project_);
        c.name = "新角色";
        // 新角色先落主题外的中性色，作者随手就能改；name 默认"新角色"以便立刻在下拉里出现。
        c.color = "#cccccc";
        context.commands.dispatch(
            std::make_unique<core::AddCharacterCommand>(project_, std::move(c)));
        selected_ = project_->characters.empty() ? 0 : project_->characters.size() - 1;
    }

    ui.separator();
    draw_character_list(context);
    ui.separator();

    if (selected_ < project_->characters.size()) {
        draw_editor(context);
    } else {
        ui.text_disabled("请选择一个角色进行编辑");
    }

    // 删除确认弹窗放最后：删除会重建 characters，绝不能在遍历列表时执行。
    draw_delete_confirm(context);
}

void CharacterPanel::draw_character_list(core::AppContext& context) {
    Ui ui(context.theme);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float line_h = ImGui::GetTextLineHeight();

    for (std::size_t i = 0; i < project_->characters.size(); ++i) {
        const gal::ir::Character& c = project_->characters[i];
        ImGui::PushID(static_cast<int>(i));

        const bool selected = (i == selected_);
        // Selectable 只当命中区（标签留空 ##row），行内内容用 DrawList 画，
        // 这样色块 / 显示名 / 右侧 id·立绘 能在同一行精确排布。
        if (ImGui::Selectable("##row", selected, ImGuiSelectableFlags_AllowDoubleClick)) {
            // 注意别在这里清 pending_before_：本帧稍后 draw_editor 里的旧控件会
            // IsItemDeactivatedAfterEdit 提交，清空会让这次编辑丢掉撤销命令。
            selected_ = i;
        }
        const ImVec2 rmin = ImGui::GetItemRectMin();
        const ImVec2 rmax = ImGui::GetItemRectMax();
        const float pad = (rmax.y - rmin.y - line_h) * 0.5f;

        // 左侧色块（空颜色回退为白，描边提示）。
        float rgb[3];
        hex_to_rgb(c.color, rgb);
        const ImU32 col = ImGui::ColorConvertFloat4ToU32(ImVec4(rgb[0], rgb[1], rgb[2], 1.0f));
        const ImVec2 smin(rmin.x + 6.0f, rmin.y + pad);
        const ImVec2 smax(smin.x + line_h, smin.y + line_h);
        dl->AddRectFilled(smin, smax, col, 3.0f);
        dl->AddRect(smin, smax, IM_COL32(255, 255, 255, 40), 3.0f);

        // 显示名（空名退回 id）。
        const std::string title = c.name.empty() ? c.id : c.name;
        const float text_x = smax.x + 8.0f;
        dl->AddText(ImVec2(text_x, rmin.y + pad),
                    ImGui::GetColorU32(ImGuiCol_Text), title.c_str());

        // 右对齐：id · 立绘。
        const std::string meta = c.sprite.empty() ? c.id : (c.id + "  ·  " + c.sprite);
        const ImVec2 meta_sz = ImGui::CalcTextSize(meta.c_str());
        dl->AddText(ImVec2(rmax.x - meta_sz.x - 6.0f, rmin.y + pad),
                    ImGui::GetColorU32(ImGuiCol_TextDisabled), meta.c_str());

        ImGui::PopID();
    }
    if (project_->characters.empty()) {
        ui.text_disabled("暂无角色，点上方「+ 新增角色」开始");
    }
}

bool CharacterPanel::sprite_combo(const char* id, std::string* value, std::string* before) {
    // 立绘候选 = 工程里所有图片资源 id。资源少时一个下拉足够，不必跳到资源浏览器。
    std::vector<std::string> options;
    for (const gal::ir::Resource& r : project_->resources) {
        if (r.type == "image") options.push_back(r.id);
    }

    std::string preview = value->empty() ? std::string("（无）") : *value;
    if (!value->empty()) {
        bool found = false;
        for (const std::string& o : options) if (o == *value) { found = true; break; }
        if (!found) preview += "（缺失）";
    }

    bool changed = false;
    ImGui::SetNextItemWidth(-1.0f);
    if (ImGui::BeginCombo(id, preview.c_str())) {
        if (ImGui::Selectable("（无）", value->empty())) {
            value->clear();
            changed = true;
        }
        for (const std::string& o : options) {
            if (ImGui::Selectable(o.c_str(), *value == o)) {
                *value = o;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (changed && before != nullptr) *before = *value; // 供调用方记录最终值
    return changed;
}

void CharacterPanel::draw_editor(core::AppContext& context) {
    Ui ui(context.theme);
    gal::ir::Character& c = project_->characters[selected_];
    const std::size_t index = selected_;

    ui.section("编辑角色 · " + (c.name.empty() ? c.id : c.name));

    // 与剧情编辑面板同款：编辑过程实时写 IR，失焦时回滚并派发命令，命令才能捕获旧值。
    // 但目标下标必须用「激活控件时记录的 index」：点走另一个角色会复用同一批
    // ImGui 控件 ID，此时 selected_ 已经指向别的角色，按它提交会把 A 的最终值
    // 连同 B 的现状一起写进命令（或写到错误的角色）。
    const auto commit_atomic = [&](std::size_t target_index, core::CharacterField field,
                                   const std::string& before) {
        if (target_index >= project_->characters.size()) return;
        gal::ir::Character& target = project_->characters[target_index];
        const std::string current = core::character_field_get(target, field);
        if (current == before) return;
        // 先回滚到编辑前的值，命令 execute 时从 IR 读到的 old_value 才是真正的旧值。
        core::character_field_set(target, field, before);
        context.commands.dispatch(std::make_unique<core::SetCharacterFieldCommand>(
            project_, target_index, field, current));
    };
    const auto flush = [&](core::CharacterField field, unsigned int item_id) {
        const auto it = pending_before_.find(item_id);
        if (it == pending_before_.end()) return;
        commit_atomic(it->second.index, field, it->second.before);
        pending_before_.erase(it);
    };

    // 通用文本行：激活记旧值，失焦提交。
    const auto row_text = [&](const char* label, const char* id, core::CharacterField field,
                              std::string* value) {
        ui.property_label(label);
        ImGui::PushID(id);
        const std::string before = *value;
        ImGui::InputText("##input", value);
        const ImGuiID item_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_before_[item_id] = {index, before};
        if (ImGui::IsItemDeactivatedAfterEdit()) flush(field, item_id);
        ImGui::PopID();
    };

    row_text("角色 id", "id", core::CharacterField::Id, &c.id);
    row_text("显示名", "name", core::CharacterField::Name, &c.name);
    // 提示：speaker 存的是显示名，改显示名不会回填历史对白。
    {
        // 姓名框/对白着色：ColorEdit3，拖动实时写 IR，失焦提交一条命令。
        ui.property_label("颜色");
        ImGui::PushID("color");
        float rgb[3];
        hex_to_rgb(c.color, rgb);
        const std::string before_color = c.color;
        if (ImGui::ColorEdit3("##color_edit", rgb,
                              ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoAlpha)) {
            c.color = rgb_to_hex(rgb[0], rgb[1], rgb[2]);
        }
        const ImGuiID color_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_before_[color_id] = {index, before_color};
        ImGui::SameLine();
        ImGui::TextDisabled("%s%s", c.color.c_str(),
                            c.color.empty() ? "（用主题默认）" : "");
        if (ImGui::IsItemDeactivatedAfterEdit()) flush(core::CharacterField::Color, color_id);
        ImGui::PopID();
    }

    // 立绘：下拉从工程图片资源里选（快选），下面再给一个资源引用字段（拖拽赋值 +
    // 缩略图预览 + 缺失提示），两条路都写同一个 c.sprite、都走可撤销命令。
    ui.property_label("立绘");
    {
        ImGui::PushID("sprite");
        const std::string before_sprite = c.sprite;
        std::string after;
        if (sprite_combo("##sprite", &c.sprite, &after)) {
            commit_atomic(index, core::CharacterField::Sprite, before_sprite);
        }
        // 资源引用字段（标签留空：字段语义已由上方"立绘"给出）：支持手填 / 从资源
        // 面板拖拽赋值 / 缩略图预览 / id 填错时变红提示「资源不存在」。
        const std::string before_ref = c.sprite;
        if (asset_ref_field("", &c.sprite, *project_, thumbnail_, "##sprite_ref")) {
            commit_atomic(index, core::CharacterField::Sprite, before_ref);
        }
        ImGui::PopID();
    }

    // 描述：多行文本，同一套提交时序。
    ui.property_label("描述");
    {
        ImGui::PushID("description");
        const std::string before = c.description;
        ImGui::InputTextMultiline("##desc", &c.description, ImVec2(-1.0f, 60.0f));
        const ImGuiID item_id = ImGui::GetItemID();
        if (ImGui::IsItemActivated()) pending_before_[item_id] = {index, before};
        if (ImGui::IsItemDeactivatedAfterEdit()) flush(core::CharacterField::Description, item_id);
        ImGui::PopID();
    }

    // 删除：先记下要删谁，弹确认框（带"有 N 处对白引用"提示），确认后帧末执行。
    ui.separator();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.42f, 0.42f, 1.0f));
    if (ImGui::Button("删除此角色")) {
        pending_delete_ = static_cast<std::ptrdiff_t>(index);
        pending_delete_id_ = c.id;
        ImGui::OpenPopup("确认删除角色");
    }
    ImGui::PopStyleColor();
}

void CharacterPanel::draw_delete_confirm(core::AppContext& context) {
    const auto cancel_delete = [this]() {
        pending_delete_ = -1;
        pending_delete_id_.clear();
    };
    if (pending_delete_ < 0) return;

    // 弹窗标题带 ##id 保持稳定；每次打开都按当前数据重算引用数。
    if (!ImGui::BeginPopupModal("确认删除角色", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        // 弹窗被关闭（点 X / Esc）就放弃本次删除。
        cancel_delete();
        return;
    }

    // 弹窗跨帧存活期间作者仍可能按 Ctrl+Z/Ctrl+Y（编辑器级快捷键不受 ImGui 模态
    // 限制），角色表会被撤销/重做重建，旧下标可能指向另一个角色。确认前用点击时
    // 记下的 id 重新定位；定位不到说明这个角色已被撤销掉，直接放弃删除。
    std::size_t index = static_cast<std::size_t>(pending_delete_);
    if (index >= project_->characters.size()
        || project_->characters[index].id != pending_delete_id_) {
        std::size_t found = project_->characters.size();
        for (std::size_t i = 0; i < project_->characters.size(); ++i) {
            if (project_->characters[i].id == pending_delete_id_) {
                found = i;
                break;
            }
        }
        if (found == project_->characters.size()) {
            cancel_delete();
            ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return;
        }
        index = found;
        pending_delete_ = static_cast<std::ptrdiff_t>(found);
    }

    const gal::ir::Character& c = project_->characters[index];
    const int refs = ir::count_speaker_references(*project_, c.name);
    ImGui::Text("确定删除角色「%s」？", c.name.c_str());
    if (refs > 0) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.85f, 0.4f, 1.0f));
        ImGui::TextWrapped("有 %d 处对白引用此角色。删除后这些对白的说话人文本保留，"
                           "但不再关联角色（无姓名着色、不出现在下拉高亮里）。", refs);
        ImGui::PopStyleColor();
    } else {
        ImGui::TextDisabled("没有对白引用此角色。");
    }

    if (ImGui::Button("取消")) {
        cancel_delete();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("删除", ImVec2(0.0f, 0.0f))) {
        // 删除经命令：被删角色由命令自己保存，undo 才能原样插回。
        context.commands.dispatch(
            std::make_unique<core::RemoveCharacterCommand>(project_, index));
        cancel_delete();
        selected_ = 0;
        pending_before_.clear();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

} // namespace gal::editor::ui_imgui
