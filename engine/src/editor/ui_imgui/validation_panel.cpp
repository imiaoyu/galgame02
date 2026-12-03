#include "gal/editor/ui_imgui/validation_panel.h"

#include "gal/ui/theme.h"
#include "gal/util/color_util.h"

#include "imgui.h"

#include <algorithm>
#include <cstdio>
#include <string>

namespace gal::editor::ui_imgui {
namespace {

// 严重度是语义色，必须走主题 token（浅色主题下写死的红/黄会对比度失控）。
ImVec4 severity_color(const gal::ui::Theme& theme, gal::ir::IssueSeverity severity) {
    switch (severity) {
        case gal::ir::IssueSeverity::Error:
            return gal::util::theme_to_imvec4(theme.color(gal::ui::ThemeColor::DangerFg));
        case gal::ir::IssueSeverity::Warning:
            return gal::util::theme_to_imvec4(theme.color(gal::ui::ThemeColor::WarningFg));
        case gal::ir::IssueSeverity::Info:
            return gal::util::theme_to_imvec4(theme.color(gal::ui::ThemeColor::InfoFg));
    }
    return gal::util::theme_to_imvec4(theme.color(gal::ui::ThemeColor::TextPrimary));
}

std::string issue_label(const gal::ir::ValidationIssue& issue) {
    std::string prefix;
    if (!issue.scene_id.empty()) {
        prefix = issue.scene_title.empty() ? issue.scene_id : issue.scene_title;
        if (!issue.node_title.empty()) {
            prefix += " / " + issue.node_title;
        } else if (!issue.node_id.empty()) {
            prefix += " / " + issue.node_id;
        }
        prefix += "：";
    }
    return prefix + issue.message;
}

} // namespace

ValidationPanel::ValidationPanel(gal::ir::Project* project) : project_(project) {}

void ValidationPanel::refresh() {
    if (project_ == nullptr) {
        report_ = gal::ir::ValidationReport{};
        return;
    }
    gal::ir::ValidationOptions options;
    // 资源存在性检查用 app 层注入的 assets 根（跟随工程保存目录）。为空回退到
    // 相对 "assets/"，与未注入时的既有行为一致。此前硬编码相对 "assets/"，工程
    // 保存到自定义目录后会相对 cwd 找资源，找不到就误报"资源文件缺失"。
    options.asset_root = asset_root_.empty() ? "assets/" : asset_root_;
    options.check_resource_files = true;
    report_ = gal::ir::validate_project(*project_, options);
}

void ValidationPanel::draw(core::AppContext& context) {
    if (project_ == nullptr) {
        ImGui::TextDisabled("未载入工程");
        return;
    }

    // IR 没有 dirty 标记，按时间节流重跑：6 节点的工程每次 < 0.1ms，代价可忽略。
    const double now = ImGui::GetTime();
    if (now - last_refresh_time_ > 1.0) {
        refresh();
        last_refresh_time_ = now;
    }

    // ---- 工具条：重新校验 / 统计 / 仅错误 ----
    // 窄栏自适应（面板UI审查 第71行）：按可用宽度决定统计文案与「仅错误」是否换到下一行，
    // 不写死像素，避免窄窗口下「仅错误」被裁。
    const float toolbar_w = ImGui::GetContentRegionAvail().x;
    const ImGuiStyle& style = ImGui::GetStyle();
    char summary_buf[96];
    if (report_.ok()) {
        std::snprintf(summary_buf, sizeof(summary_buf), "通过 · %zu 警告", report_.warnings);
    } else {
        std::snprintf(summary_buf, sizeof(summary_buf), "%zu 错误 · %zu 警告", report_.errors,
                      report_.warnings);
    }
    const float button_w = ImGui::CalcTextSize("重新校验").x + style.FramePadding.x * 2.0f;
    const float summary_w = ImGui::CalcTextSize(summary_buf).x;
    const float checkbox_w = ImGui::CalcTextSize("仅错误").x + ImGui::GetFrameHeight()
                             + style.FramePadding.x * 2.0f;

    float line_w = button_w;
    if (ImGui::Button("重新校验")) {
        refresh();
        last_refresh_time_ = ImGui::GetTime();
    }

    if (line_w + summary_w > toolbar_w) {
        ImGui::NewLine();
        line_w = 0.0f;
    } else {
        ImGui::SameLine();
        line_w += summary_w;
    }
    const ImVec4 summary_color =
        report_.ok() ? gal::util::theme_to_imvec4(
                           context.theme.color(gal::ui::ThemeColor::SuccessFg))
                     : gal::util::theme_to_imvec4(
                           context.theme.color(gal::ui::ThemeColor::DangerFg));
    ImGui::TextColored(summary_color, "%s", summary_buf);

    if (line_w + checkbox_w > toolbar_w) {
        ImGui::NewLine();
    } else {
        ImGui::SameLine();
    }
    ImGui::Checkbox("仅错误", &errors_only_);
    ImGui::Separator();

    if (report_.empty()) {
        ImGui::TextDisabled("没有发现问题");
        return;
    }

    if (ImGui::BeginChild("##validation_list", ImVec2(0.0f, 0.0f))) {
        const float list_w = ImGui::GetContentRegionAvail().x;
        int row = 0;
        for (const gal::ir::ValidationIssue& issue : report_.issues) {
            if (errors_only_ && issue.severity != gal::ir::IssueSeverity::Error) continue;
            // 同一个节点的同类问题文案可能完全相同，必须补 ID 否则 Selectable 会撞 ID。
            ImGui::PushID(row++);

            const std::string label = issue_label(issue);
            const char* severity = gal::ir::severity_label(issue.severity);
            const float row_left = ImGui::GetCursorPosX();
            const float row_top = ImGui::GetCursorScreenPos().y;
            const float base_x = ImGui::GetWindowPos().x + row_left;

            // 严重度占左侧固定一列，正文从它右侧开始并整体对齐；行高用 CalcTextSize
            // 按同一宽度预先算出。此前为了量高度先 TextUnformatted 画一遍、再叠着画
            // 一遍带严重度前缀的正文：两次换行宽度不同，正文会重影/错行，命中区也偏矮。
            const float usable_w = std::max(1.0f, list_w - row_left);
            const float severity_w =
                ImGui::CalcTextSize(severity).x + ImGui::GetStyle().ItemSpacing.x;
            const float text_w = std::max(20.0f, usable_w - severity_w);
            const ImVec2 text_size =
                ImGui::CalcTextSize(label.c_str(), nullptr, false, text_w);
            const float row_height = std::max(text_size.y, ImGui::GetTextLineHeight());

            // 整行点击命中区：Selectable 不带文字，只提供全宽高亮与点击。
            ImGui::SetCursorScreenPos(ImVec2(base_x, row_top));
            const bool clicked = ImGui::Selectable("##issue_row", false,
                                                   ImGuiSelectableFlags_AllowOverlap,
                                                   ImVec2(usable_w, row_height));

            // 文字叠在命中区之上，每帧只画一次。
            ImGui::PushStyleColor(ImGuiCol_Text, severity_color(context.theme, issue.severity));
            ImGui::SetNextItemAllowOverlap();
            ImGui::SetCursorScreenPos(ImVec2(base_x, row_top));
            ImGui::TextUnformatted(severity);
            ImGui::PopStyleColor();

            ImGui::SetNextItemAllowOverlap();
            ImGui::SetCursorScreenPos(ImVec2(base_x + severity_w, row_top));
            ImGui::PushTextWrapPos(row_left + severity_w + text_w);
            ImGui::TextUnformatted(label.c_str());
            ImGui::PopTextWrapPos();

            if (clicked && locate_ && !issue.scene_id.empty()) {
                locate_(issue.scene_id, issue.node_id);
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}

} // namespace gal::editor::ui_imgui
