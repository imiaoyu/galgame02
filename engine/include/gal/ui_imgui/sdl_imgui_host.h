#pragma once

// ---------------------------------------------------------------------------
// SDL3 窗口 + OpenGL 3.3 context + ImGui 的完整生命周期。
//
// 编辑器与独立播放器对「窗口怎么开、ImGui 怎么初始化、失败后怎么清理」没有分歧；
// 各写一份只会让分步清理的坑复现两次（本项目已经踩过一次：漏关 backend 导致退出崩）。
// 因此把这段基础设施收成一个类，两端共用。
// ---------------------------------------------------------------------------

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
};

} // namespace gal::ui_imgui
