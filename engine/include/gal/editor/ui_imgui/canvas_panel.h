#pragma once

#include "gal/editor/core/app_context.h"
#include "gal/editor/panel/panel.h"

#include <string_view>

namespace gal::editor::ui_imgui {

// 舞台画布面板。
//
// 渲染链路：RenderCore(Skia Ganesh / OpenGL) 渲染到 FBO 纹理
//          -> 纹理 ID 作为 ImTextureID
//          -> ImGui::Image 直接显示。
//
// 之所以不写 ImGui 的 Skia 后端：ImGui 官方后端已有 OpenGL3，
// 让 Skia 复用同一个 GL context 即可，纹理跨层传递退化成一次整数传递，
// 也避免了两套渲染后端在同一帧内的状态与同步问题。
// 这是 PoC 阶段 V2 必须验证的点（共享 device / 帧内提交顺序 / 纹理生命周期）。
class CanvasPanel : public panel::Panel {
public:
    panel::PanelId id() const override { return panel::PanelId::StageCanvas; }
    std::string_view title() const override { return "舞台"; }
    void draw(core::AppContext& context) override;

    // 由渲染后端注入当前帧的画布纹理
    void set_texture(unsigned int gl_texture, int width, int height);

    // 画布输入（归一化坐标），由输入适配层转发给 RenderCore
    void forward_input(float normalized_x, float normalized_y, bool pressed);

private:
    // 无纹理时的可信舞台占位预览（DrawList 绘制，字体/纹理就绪前的 Demo 用）
    void draw_placeholder(core::AppContext& context);

    unsigned int texture_ = 0;
    int width_ = 0;
    int height_ = 0;
};

} // namespace gal::editor::ui_imgui
