#include "gal/ui_imgui/sdl_imgui_host.h"

#include "gal/ui_imgui/font_manager.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

namespace gal::ui_imgui {

SdlImguiHost::~SdlImguiHost() {
    destroy();
}

bool SdlImguiHost::create(const Config& config) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL 初始化失败: %s", SDL_GetError());
        return false;
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);

    Uint32 flags = SDL_WINDOW_OPENGL;
    if (config.resizable) flags |= SDL_WINDOW_RESIZABLE;
    window_ = SDL_CreateWindow(config.title.c_str(), config.width, config.height, flags);
    if (window_ == nullptr) {
        SDL_Log("窗口创建失败: %s", SDL_GetError());
        destroy();
        return false;
    }

    gl_context_ = static_cast<void*>(SDL_GL_CreateContext(window_));
    if (gl_context_ == nullptr) {
        SDL_Log("OpenGL 上下文创建失败: %s", SDL_GetError());
        destroy();
        return false;
    }
    SDL_GL_SetSwapInterval(1);

    if (!init_imgui(config)) {
        destroy();
        return false;
    }
    ready_ = true;
    return true;
}

bool SdlImguiHost::init_imgui(const Config& config) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    imgui_context_created_ = true;

    ImGuiIO& io = ImGui::GetIO();
    if (config.docking) io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;

    gal::ui_imgui::FontManager fonts;
    if (!fonts.load(io, config.font_size)) {
        SDL_Log("CJK 字体加载失败，回退到 ImGui 默认字体（中文将显示为 ??）");
        io.Fonts->AddFontDefault();
        io.FontDefault = io.Fonts->Fonts[0];
        font_path_.clear();
    } else {
        font_path_ = fonts.loaded_path();
        SDL_Log("已加载 CJK 字体: %s", font_path_.c_str());
    }

    if (!ImGui_ImplSDL3_InitForOpenGL(window_, static_cast<SDL_GLContext>(gl_context_))) {
        shutdown_imgui();
        return false;
    }
    imgui_sdl3_ready_ = true;
    if (!ImGui_ImplOpenGL3_Init("#version 330 core")) {
        shutdown_imgui();
        return false;
    }
    imgui_gl3_ready_ = true;
    return true;
}

void SdlImguiHost::shutdown_imgui() {
    // 按初始化的逆序清理：任一步失败时只关已成功的步骤，避免泄漏与重复关闭。
    if (imgui_gl3_ready_) {
        ImGui_ImplOpenGL3_Shutdown();
        imgui_gl3_ready_ = false;
    }
    if (imgui_sdl3_ready_) {
        ImGui_ImplSDL3_Shutdown();
        imgui_sdl3_ready_ = false;
    }
    if (imgui_context_created_) {
        ImGui::DestroyContext();
        imgui_context_created_ = false;
    }
}

void SdlImguiHost::destroy() {
    shutdown_imgui();
    if (gl_context_ != nullptr) {
        SDL_GL_DestroyContext(static_cast<SDL_GLContext>(gl_context_));
        gl_context_ = nullptr;
    }
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    if (SDL_WasInit(SDL_INIT_VIDEO)) SDL_Quit();
    ready_ = false;
}

void SdlImguiHost::begin_frame() {
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplSDL3_NewFrame();
    ImGui::NewFrame();
}

void SdlImguiHost::end_frame(unsigned int clear_rgba) {
    ImGui::Render();

    const ImVec2 display = ImGui::GetIO().DisplaySize;
    glViewport(0, 0, static_cast<int>(display.x), static_cast<int>(display.y));
    glClearColor(static_cast<float>((clear_rgba >> 24) & 0xFFu) / 255.0f,
                 static_cast<float>((clear_rgba >> 16) & 0xFFu) / 255.0f,
                 static_cast<float>((clear_rgba >> 8) & 0xFFu) / 255.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    // 帧渲染完成、swap 之前：此刻 back buffer 是完整最终画面，是读 framebuffer 存
    // 截图的唯一正确时机。编辑器不设 hook（为空），行为不变。
    if (post_render_hook_) post_render_hook_();
    SDL_GL_SwapWindow(window_);
}

} // namespace gal::ui_imgui
