#pragma once

// ---------------------------------------------------------------------------
// SDL3 窗口 + OpenGL 3.3 context + ImGui 的完整生命周期。
//
// 编辑器与独立播放器对「窗口怎么开、ImGui 怎么初始化、失败后怎么清理」没有分歧；
// 各写一份只会让分步清理的坑复现两次（本项目已经踩过一次：漏关 backend 导致退出崩）。
// 因此把这段基础设施收成一个类，两端共用。
// ---------------------------------------------------------------------------

#include <functional>
#include <string>

struct SDL_Window;

namespace gal::ui_imgui {

class SdlImguiHost {
public:
    SdlImguiHost() = default;
    ~SdlImguiHost();

    SdlImguiHost(const SdlImguiHost&) = delete;
    SdlImguiHost& operator=(const SdlImguiHost&) = delete;

    struct Config {
        std::string title = "Galgame";
        int width = 1600;
        int height = 900;
        bool resizable = true;
        bool docking = false;   // 编辑器需要 DockSpace；播放器不需要
        float font_size = 19.0f;
    };

    // 任一步失败都会自动回滚已完成的部分，可直接 return false。
    bool create(const Config& config);
    void destroy();

    bool ready() const { return ready_; }
    SDL_Window* window() const { return window_; }
    // 实际加载到的 CJK 字体路径；空串表示回退到默认字体（中文会变成 ??）。
    const std::string& font_path() const { return font_path_; }

    void begin_frame();                      // NewFrame 三连
    void end_frame(unsigned int clear_rgba); // Render + clear + swap

    // ---------------------------------------------------------------------------
    // 帧渲染后钩子：在 ImGui 已把本帧画到 GL back buffer（RenderDrawData 完成）之后、
    // SDL_GL_SwapWindow 交换之前触发。此刻 back buffer 上是**完整的最终画面**（含雪/雨/
    // 滤镜/立绘），是读取 framebuffer 存截图的唯一正确时机——swap 之后 back buffer 内容
    // 未定义。用途：播放器 --screenshot 模式在这里 glReadPixels 存 PNG 后退出，绕过
    // 「沙箱无法注入鼠标进游戏」的限制，实现真机 GL 管线的自动化截图冒烟。
    // 编辑器不设 hook，行为完全不变。以 void() 形式调用，hook 内部自行处理像素读取。
    // ---------------------------------------------------------------------------
    void set_post_render_hook(std::function<void()> hook) { post_render_hook_ = std::move(hook); }

private:
    bool init_imgui(const Config& config);
    void shutdown_imgui();

    SDL_Window* window_ = nullptr;
    void* gl_context_ = nullptr;   // SDL_GLContext（以 void* 保存，头文件不引 SDL）
    bool imgui_context_created_ = false;
    bool imgui_sdl3_ready_ = false;
    bool imgui_gl3_ready_ = false;
    bool ready_ = false;
    std::string font_path_;
    std::function<void()> post_render_hook_;   // 帧渲染完成后（swap 前）触发，可为空
};

} // namespace gal::ui_imgui
