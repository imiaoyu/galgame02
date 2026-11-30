#include "gal/editor/ui_imgui/canvas_panel.h"

#include "gal/editor/ui_imgui/widgets.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>

namespace gal::editor::ui_imgui {
namespace {

constexpr float kStageAspect = 16.0f / 9.0f;
constexpr float kMinStageHeight = 200.0f;

} // namespace

void CanvasPanel::set_texture(unsigned int gl_texture, int width, int height) {
    texture_ = gl_texture;
    width_ = width;
    height_ = height;
}

void CanvasPanel::forward_input(float normalized_x, float normalized_y, bool pressed) {
    // TODO(B-02): 转发给 RenderCore 的视口与命中测试（见 docs/待办清单与后续计划.md）
    (void)normalized_x;
    (void)normalized_y;
    (void)pressed;
}

void CanvasPanel::draw_placeholder(core::AppContext& context) {
    const ImVec2 avail = ImGui::GetContentRegionAvail();

    // 在可用区域内取最大的 16:9 舞台，保证不变形
    float stage_w = std::min(avail.x, avail.y * kStageAspect);
    if (stage_w <= 0.0f) {
        return;
    }
    float stage_h = stage_w / kStageAspect;

    // 面板被压得很小时仍保留可读的最小高度；但可用区域本来就比最小高度矮时
    // 不再强行撑高（原逻辑会画出窗口外/被裁），改为两轴都不超过可用区。
    if (stage_h < kMinStageHeight) {
        stage_h = std::min(kMinStageHeight, avail.y);
        stage_w = std::min(stage_h * kStageAspect, avail.x);
    }

    // 居中于可用区域
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    // 先提交一个占位 item 撑开窗口内容边界：后面用 SetCursorScreenPos 在舞台内
    // 定位文字时，若光标越过未注册的边界会触发 ImGui 断言。
    ImGui::Dummy(ImVec2(avail.x, stage_h));
    const ImVec2 center(cursor.x + avail.x * 0.5f, cursor.y + avail.y * 0.5f);
    const ImVec2 p_min(center.x - stage_w * 0.5f, center.y - stage_h * 0.5f);
    const ImVec2 p_max(center.x + stage_w * 0.5f, center.y + stage_h * 0.5f);

    ImDrawList* dl = ImGui::GetWindowDrawList();

    // 1) 背景：夜空蓝 -> 淡紫 的渐变，模拟场景背景
    dl->AddRectFilledMultiColor(
        p_min, p_max,
        IM_COL32(24, 28, 74, 255),    // 左上 深夜蓝
        IM_COL32(62, 44, 112, 255),   // 右上 偏紫
        IM_COL32(138, 104, 168, 255), // 右下 淡紫
        IM_COL32(76, 66, 138, 255));  // 左下 蓝紫

    // 2) 地面 / 远景：底部一条深色带
    const float ground_top = p_max.y - stage_h * 0.20f;
    dl->AddRectFilled(ImVec2(p_min.x, ground_top), p_max, IM_COL32(20, 18, 38, 235));

    // 3) 两个立绘占位：头 + 身的简单几何组合，带半透明描边
    //    随 GetTime() 做极轻微的呼吸浮动，避免完全静止
    const double t = ImGui::GetTime();
    const float bob_amp = stage_h * 0.006f;
    const float breathe_l = static_cast<float>(std::sin(t * 1.1)) * bob_amp;
    const float breathe_r = static_cast<float>(std::sin(t * 1.1 + 1.7)) * bob_amp;

    const float body_w = stage_w * 0.105f;
    const float body_h = stage_h * 0.42f;
    const float head_r = stage_w * 0.030f;
    const float body_bottom = ground_top + stage_h * 0.02f;
    const float body_rounding = body_w * 0.28f;

    const auto draw_figure = [&](float cx, float bob, ImU32 fill, ImU32 outline) {
        const ImVec2 body_min(cx - body_w * 0.5f, body_bottom - body_h + bob);
        const ImVec2 body_max(cx + body_w * 0.5f, body_bottom + bob);
        dl->AddRectFilled(body_min, body_max, fill, body_rounding);
        dl->AddRect(body_min, body_max, outline, body_rounding, 1.5f);
        const ImVec2 head_center(cx, body_min.y - head_r * 0.65f);
        dl->AddCircleFilled(head_center, head_r, fill);
        dl->AddCircle(head_center, head_r, outline, 0, 1.5f);
    };

    draw_figure(p_min.x + stage_w * 0.30f, breathe_l,
                IM_COL32(188, 196, 240, 60), IM_COL32(214, 222, 255, 130));
    draw_figure(p_min.x + stage_w * 0.70f, breathe_r,
                IM_COL32(228, 186, 226, 60), IM_COL32(255, 222, 246, 130));

    // 4) 底部对话框：半透明深色圆角矩形 + 细边框
    const ImVec2 dialog_min(p_min.x + stage_w * 0.06f, p_max.y - stage_h * 0.27f);
    const ImVec2 dialog_max(p_max.x - stage_w * 0.06f, p_max.y - stage_h * 0.05f);
    const float dialog_w = dialog_max.x - dialog_min.x;
    dl->AddRectFilled(dialog_min, dialog_max, IM_COL32(16, 16, 32, 215), 10.0f);
    dl->AddRect(dialog_min, dialog_max, IM_COL32(186, 176, 224, 170), 10.0f, 1.0f);

    // 对话框右上角姓名框
    const ImVec2 name_min(dialog_min.x + dialog_w * 0.58f, dialog_min.y - stage_h * 0.05f);
    const ImVec2 name_max(dialog_min.x + dialog_w * 0.82f, dialog_min.y + stage_h * 0.04f);
    dl->AddRectFilled(name_min, name_max, IM_COL32(34, 30, 62, 235), 6.0f);
    dl->AddRect(name_min, name_max, IM_COL32(186, 176, 224, 170), 6.0f, 1.0f);

    // 文字用 ImGui 正常排版，颜色经 Ui 包装取自 context.theme
    Ui ui(context.theme);

    // 5) 左上角舞台标记（text_disabled 色）
    ImGui::SetCursorScreenPos(ImVec2(p_min.x + 10.0f, p_min.y + 6.0f));
    ui.text_disabled("[舞台预览 · 占位渲染]");

    // 对白（TextPrimary）与姓名（TextSecondary）
    ImGui::SetCursorScreenPos(
        ImVec2(dialog_min.x + 12.0f, dialog_min.y + (dialog_max.y - dialog_min.y) * 0.42f));
    ui.text_primary("樱：……这份约定，我会一直记得。");

    ImGui::SetCursorScreenPos(ImVec2(name_min.x + 8.0f, name_min.y + stage_h * 0.012f));
    ui.text_secondary("樱");

    // 把光标推进到舞台下方，保证面板后续内容排版正确。
    // 必须紧跟一个 Dummy 提交 item，否则 SetCursorScreenPos 越过内容边界会触发 ImGui 断言。
    ImGui::SetCursorScreenPos(ImVec2(cursor.x, p_max.y + ImGui::GetStyle().ItemSpacing.y));
    ImGui::Dummy(ImVec2(1.0f, 1.0f));
}

void CanvasPanel::draw(core::AppContext& context) {
    if (texture_ == 0 || width_ <= 0 || height_ <= 0) {
        draw_placeholder(context);
        return;
    }

    const ImVec2 size(static_cast<float>(width_), static_cast<float>(height_));
    const ImVec2 origin = ImGui::GetCursorScreenPos();

    ImGui::Image(static_cast<ImTextureID>(static_cast<intptr_t>(texture_)), size);

    // 输入转发：把 ImGui 的屏幕坐标换算成画布归一化坐标
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemHovered()) {
        const float x = (io.MousePos.x - origin.x) / size.x;
        const float y = (io.MousePos.y - origin.y) / size.y;
        forward_input(x, y, ImGui::IsMouseDown(ImGuiMouseButton_Left));
    }
}

} // namespace gal::editor::ui_imgui
