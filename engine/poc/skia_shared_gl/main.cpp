// C-01 PoC: ImGui(OpenGL3) + Skia Ganesh 共享同一 GL Context
//
// 目的：验证本项目最大技术风险点——ImGui 的 OpenGL3 后端和 Skia Ganesh 能否
//       attach 到 SDL3 创建的**同一个** GL context，并在一帧内正确协作。
//
// 验证的四个问题（对应 FINDINGS.md）：
//   Q1 共享 context 可行吗？  —— GrDirectContext::MakeGL() attach 到 SDL 的 context
//   Q2 帧内提交顺序对吗？      —— ImGui 画底 → Skia 画到 GL-backed surface → ImGui 把该
//                                 surface 的 texture 当 Image 画出来
//   Q3 纹理生命周期归谁？      —— SkSurface 持有 GL texture；跨帧复用同一 surface
//   Q4 像素一致性             —— 同一份 skia_draw_scene() 同时喂编辑器画布和运行时舞台
//
// 状态：**已编写、未编译/未运行**。本环境无法获取 Skia（见 README.md「环境阻塞」）。
//       代码按本仓库 third_party/skia 的真实头文件签名编写（include/gpu/ganesh/...），
//       并复用主工程 src/ui_imgui/sdl_imgui_host.cpp 的 SDL3+ImGui 初始化模式，
//       以便 Skia 一旦就位即可直接编译。
//
// 设计要点（帧内顺序，见 render_frame 注释）：
//   1. glClear 清默认 framebuffer
//   2. Skia 在**离屏** GL texture 上画场景（不碰默认 framebuffer，不碰 ImGui 状态）
//   3. ImGui RenderDrawData 把 UI（含第 2 步的 texture 作为 Image）画到默认 framebuffer
//   4. SwapWindow

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl3.h"

// Skia —— 仅在 PoC 拿到 Skia 时启用（CMake 注入 GAL_POC_HAVE_SKIA）
#if defined(GAL_POC_HAVE_SKIA)
#include "include/core/SkCanvas.h"
#include "include/core/SkColor.h"
#include "include/core/SkImageInfo.h"
#include "include/core/SkPaint.h"
#include "include/core/SkRect.h"
#include "include/core/SkSurface.h"
#include "include/gpu/ganesh/GrBackendSurface.h"
#include "include/gpu/ganesh/GrDirectContext.h"
#include "include/gpu/ganesh/GrTypes.h"
#include "include/gpu/ganesh/SkSurfaceGanesh.h"
#include "include/gpu/ganesh/gl/GrGLBackendSurface.h"
#include "include/gpu/ganesh/gl/GrGLDirectContext.h"
#include "include/gpu/ganesh/gl/GrGLInterface.h"
#include "include/gpu/ganesh/gl/GrGLTypes.h"
#endif

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace {

constexpr int kWindowW = 960;
constexpr int kWindowH = 600;
// 离屏场景纹理尺寸（Q3：跨帧复用，尺寸固定，不每帧重建）
constexpr int kSceneW = 640;
constexpr int kSceneH = 360;

struct GlWindow {
    SDL_Window*   window    = nullptr;
    SDL_GLContext context   = nullptr;
    bool          imgui_gl3 = false;
    bool          imgui_sdl = false;
};

bool create_window(GlWindow& w) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init 失败: %s", SDL_GetError());
        return false;
    }
    // 与主工程 sdl_imgui_host.cpp 一致：GL 3.3 core
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);

    w.window = SDL_CreateWindow("C-01 Skia+ImGui shared GL PoC",
                                kWindowW, kWindowH,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
    if (!w.window) { SDL_Log("CreateWindow 失败: %s", SDL_GetError()); return false; }

    // 唯一的 GL context：ImGui 和 Skia 都 attach 到它
    w.context = SDL_GL_CreateContext(w.window);
    if (!w.context) { SDL_Log("GL context 失败: %s", SDL_GetError()); return false; }
    SDL_GL_SetSwapInterval(1);
    return true;
}

void destroy_window(GlWindow& w) {
    if (w.imgui_gl3) ImGui_ImplOpenGL3_Shutdown();
    if (w.imgui_sdl) ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    if (w.context) SDL_GL_DestroyContext(w.context);
    if (w.window) SDL_DestroyWindow(w.window);
    SDL_Quit();
}

bool init_imgui(GlWindow& w) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();
    if (!ImGui_ImplSDL3_InitForOpenGL(w.window, w.context)) return false;
    w.imgui_sdl = true;
    // 注意：ImGui 的 GL loader 用的是 SDL 提供的 proc address，与 Skia 同一 context
    if (!ImGui_ImplOpenGL3_Init("#version 330 core")) return false;
    w.imgui_gl3 = true;
    return true;
}

#if defined(GAL_POC_HAVE_SKIA)
// ---------------------------------------------------------------------------
// Q4 像素一致性：这一份绘制代码就是将来 RenderCore 的雏形。
// 编辑器画布和运行时舞台都调用它，只要 SkSurface 尺寸/原点一致，像素就一致。
// 这里画一个明显的场景：渐变背景 + 圆 + 方块，便于在截图里确认 Skia 真的画了。
// ---------------------------------------------------------------------------
void skia_draw_scene(SkCanvas* canvas, int w, int h, float t) {
    canvas->clear(SkColorSetARGB(255, 30, 60, 90));

    SkPaint paint;
    paint.setAntiAlias(true);

    // 移动的圆（证明每帧都在重绘）
    float cx = w * (0.5f + 0.35f * std::sin(t));
    paint.setColor(SkColorSetARGB(255, 240, 180, 40));
    canvas->drawCircle(cx, h * 0.45f, h * 0.22f, paint);

    // 半透明方块
    paint.setColor(SkColorSetARGB(160, 60, 200, 120));
    canvas->drawRect(SkRect::MakeXYWH(w * 0.15f, h * 0.55f, w * 0.3f, h * 0.3f), paint);

    // 边框
    paint.setColor(SkColorSetARGB(255, 255, 255, 255));
    paint.setStyle(SkPaint::kStroke_Style);
    paint.setStrokeWidth(3);
    canvas->drawRect(SkRect::MakeWH((SkScalar)w, (SkScalar)h), paint);
}

// ---------------------------------------------------------------------------
// 场景 surface：Skia 画到一张 GL texture 上（离屏），把 texture id 交给 ImGui。
// Q3 生命周期：GrDirectContext 和 SkSurface 由本 PoC 长期持有，**不每帧重建**；
// GL texture 的所有权在 SkSurface 内部（MakeRenderTarget 分配的 budgeted texture）。
// 跨帧复用安全：只要每帧画完 flush，texture 内容更新，texture id 不变。
// ---------------------------------------------------------------------------
struct SceneTarget {
    sk_sp<GrDirectContext> grContext;
    sk_sp<SkSurface>       surface;   // 后端是 GL texture
    GLuint                 textureId = 0;
    int                    w = 0, h = 0;
};

bool create_scene_target(SceneTarget& s, int w, int h) {
    // Q1 关键：GrGLMakeNativeInterface() 用当前 context（WGL，SDL 建的那个）的函数指针。
    //        它不创建新 context，只是把已 bound context 的 GL 入口包给 Skia。
    auto interface = GrGLMakeNativeInterface();
    if (!interface) { SDL_Log("GrGLMakeNativeInterface 返回 null"); return false; }
    // Q1 关键：MakeGL attach 到当前已 bound 的 context，不另起炉灶。
    s.grContext = GrDirectContext::MakeGL(interface);
    if (!s.grContext) { SDL_Log("GrDirectContext::MakeGL 失败"); return false; }
    SDL_Log("GrDirectContext OK, backend=%d", (int)s.grContext->backend());

    SkImageInfo info = SkImageInfo::MakeN32Premul(w, h);
    // MakeRenderTarget 让 Skia 分配一张 GL-backed texture 作为 render target
    s.surface = SkSurfaces::RenderTarget(s.grContext.get(), skgpu::Budgeted::kYes, info);
    if (!s.surface) { SDL_Log("SkSurfaces::RenderTarget 失败"); return false; }
    s.w = w; s.h = h;

    // Q3 桥接：从 surface 拿到后端 texture 的 GL id，交给 ImGui 当 ImTextureID。
    GrBackendTexture backendTex =
        SkSurfaces::GetBackendTexture(s.surface.get(),
                                      SkSurface::BackendHandleAccess::kFlushWrite);
    GrGLTextureInfo glInfo;
    if (!GrBackendTextures::GetGLTextureInfo(backendTex, &glInfo)) {
        SDL_Log("GetGLTextureInfo 失败");
        return false;
    }
    s.textureId = glInfo.fID;
    SDL_Log("场景 GL texture id=%u (target=0x%x)", s.textureId, glInfo.fTarget);
    return true;
}

void destroy_scene_target(SceneTarget& s) {
    // 顺序：先放 surface（内部 GL texture 随之删除），再放 grContext
    s.surface.reset();
    s.grContext.reset();
    s.textureId = 0;
}
#endif // GAL_POC_HAVE_SKIA

} // namespace

int main(int argc, char** argv) {
    int maxFrames = (argc > 1) ? std::atoi(argv[1]) : 120;

    GlWindow win;
    if (!create_window(win)) { destroy_window(win); return 1; }
    if (!init_imgui(win))    { destroy_window(win); return 1; }

#if defined(GAL_POC_HAVE_SKIA)
    SceneTarget scene;
    if (!create_scene_target(scene, kSceneW, kSceneH)) {
        SDL_Log("Skia 初始化失败 —— Q1/Q3 未验证");
        destroy_window(win);
        return 2;
    }
#else
    SDL_Log("未启用 Skia（GAL_POC_HAVE_SKIA 未定义）：仅验证 ImGui 跑帧，Skia 路径未编译");
#endif

    Uint64 start = SDL_GetPerformanceCounter();
    int frame = 0;
    bool running = true;
    while (running && frame < maxFrames) {
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            ImGui_ImplSDL3_ProcessEvent(&ev);
            if (ev.type == SDL_EVENT_QUIT) running = false;
            if (ev.type == SDL_EVENT_KEY_DOWN &&
                ev.key.key == SDLK_ESCAPE) running = false;
        }
        if (!running) break;

        float t = (float)(SDL_GetPerformanceCounter() - start) /
                  (float)SDL_GetPerformanceFrequency();

        // ---- ImGui 新帧 ----
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();

        // ---- UI：把 Skia 场景纹理当作 Image 画出来（Q2/Q3 的消费端）----
        ImGui::SetNextWindowPos(ImVec2(0, 0), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2((float)kWindowW, (float)kWindowH), ImGuiCond_Always);
        ImGui::Begin("C-01 PoC", nullptr,
                     ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoMove |
                     ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollbar);
        ImGui::Text("frame=%d  t=%.2fs", frame, t);
#if defined(GAL_POC_HAVE_SKIA)
        ImGui::Text("Skia scene texture id=%u", scene.textureId);
        // 用 Skia 画好的 GL texture 作为 ImTextureID。OpenGL 后端的 ImTextureID 就是 GL texture 名。
        ImGui::Image((ImTextureID)(intptr_t)scene.textureId,
                     ImVec2((float)kSceneW, (float)kSceneH));
#else
        ImGui::Text("(Skia 未编译，占位)");
#endif
        ImGui::End();

        // ---- 帧内提交顺序（Q2 核心）----
        ImGui::Render();

        // 1) 清默认 framebuffer
        //    SDL3 没有 SDL_GL_GetDrawableSize，用 SDL_GetWindowSizeInPixels 取像素尺寸
        int dw = 0, dh = 0;
        SDL_GetWindowSizeInPixels(win.window, &dw, &dh);
        glViewport(0, 0, dw, dh);
        glClearColor(0.08f, 0.08f, 0.10f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

#if defined(GAL_POC_HAVE_SKIA)
        // 2) Skia 在**离屏** GL texture 上画场景。
        //    关键：Skia 用自己的 GrDirectContext 操作离屏 texture，不写默认 framebuffer，
        //    也不动 ImGui 的 VAO/shader/attrib 状态。所以放在 ImGui Render 之前或之后都行，
        //    这里放在 ImGui RenderDrawData 之前——顺序清晰：先备好 texture，再让 ImGui 引用它。
        {
            SkCanvas* canvas = scene.surface->getCanvas();
            canvas->save();
            skia_draw_scene(canvas, scene.w, scene.h, t);
            canvas->restore();
            // flush 确保命令提交到 GL，texture 内容本帧可用（Q3：不 flush 会拿到旧内容）
            SkSurfaces::FlushAndSubmit(scene.surface.get());
        }
        // 让 ImGui 每帧重新看到最新的 texture 内容（texture id 未变，无需重建 ImGui 引用）
#endif

        // 3) ImGui 把 UI（含 Skia texture 作为 Image）画到默认 framebuffer
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        // 4) 呈现
        SDL_GL_SwapWindow(win.window);
        ++frame;
    }

#if defined(GAL_POC_HAVE_SKIA)
    destroy_scene_target(scene);
#endif
    destroy_window(win);
    SDL_Log("PoC 正常退出，跑完 %d 帧", frame);
    return 0;
}
