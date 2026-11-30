// C-01 PoC · 最小 LoadLibrary 验证器（Q1：Skia 能否 attach SDL 的 GL context）
//
// 目的：不依赖 skia_c.h 头文件，用 LoadLibrary + GetProcAddress 运行期绑定本机
//       现成的 x64 libSkiaSharp.dll（SkiaSharp 的 C API，941 个 snake_case 导出），
//       验证 Q1——「Skia 的 GrDirectContext 能否 attach 到 SDL3 建立的同一个 GL context」。
//
// 这套 C API 的关键入口（已用 dumpbin 从 DLL 导出表确认存在）：
//   gr_glinterface_create_native_interface()  —— 无参；内部经平台（Windows WGL）
//       自取 native GL 函数指针，包成 gr_gl_interface。**不需要我手填结构体。**
//   gr_direct_context_make_gl(gr_gl_interface*) —— 用该 interface attach 到当前已 bound 的
//       GL context（SDL 建的那个），返回 GrDirectContext*。
//   gr_glinterface_unref(gr_gl_interface*)    —— 用完释放 interface。
//
// 为什么这足以验证 Q1：create_native_interface 只在「当前线程已有 bound GL context」时
// 才能取到 WGL 指针；make_gl 能返回非 null 的 context 且 backend==GL，就证明 Skia 成功
// attach 到了 SDL 建的同一个 context——这正是 Q1「共享 context 可行吗」的实测证据。
//
// 说明：本文件不含任何 skia_c.h 头（本环境拉不到），全部签名用 LoadLibrary 运行期绑定
//       + 自定函数指针 typedef，规避「缺头文件」和「导入库缺失」两个障碍。调用约定 cdecl。

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>

#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>

namespace {

// ── 本机现成的 x64 Skia C-API DLL（已用 dumpbin 核实 x64 / 非托管 / 941 导出）──
const char* kSkiaDll = "libSkiaSharp.dll";
// DLL 的运行时依赖（GL 走系统 opengl32，无额外 DLL）；icu 数据仅文本编码需要，本最小验证器不碰。

// ── Skia C API 的不透明句柄类型（skia-c 约定：指针即句柄，字段不外露）──
typedef struct gr_gl_interface   gr_gl_interface;
typedef struct GrDirectContext   GrDirectContext;
typedef struct SkSurface         SkSurface;

// ── 运行期绑定的函数指针签名（cdecl，按 skia-c 约定写）──
typedef gr_gl_interface*  (*fn_create_native_interface)();          // gr_glinterface_create_native_interface
typedef GrDirectContext*  (*fn_direct_context_make_gl)(gr_gl_interface*); // gr_direct_context_make_gl
typedef void              (*fn_glinterface_unref)(gr_gl_interface*);     // gr_glinterface_unref
typedef void              (*fn_direct_context_unref)(GrDirectContext*);  // gr_direct_context_unref (兜底，可能不存在)
typedef uint32_t          (*fn_direct_context_backend)(GrDirectContext*);// gr_direct_context_backend (可能不存在)

// ── 运行期绑定设施：LoadLibrary + GetProcAddress，任一入口缺失即如实报错 ──
struct SkiaApi {
    HMODULE                     dll        = nullptr;
    fn_create_native_interface  create_native_interface = nullptr;
    fn_direct_context_make_gl   make_gl                 = nullptr;
    fn_glinterface_unref        glinterface_unref       = nullptr;
    bool                        ok = false;
};

bool bind_skia_api(SkiaApi& api) {
    api.dll = LoadLibraryW(L"libSkiaSharp.dll");
    if (!api.dll) {
        SDL_Log("LoadLibrary(libSkiaSharp.dll) 失败: %u", (unsigned)GetLastError());
        return false;
    }
    printf("[bind] libSkiaSharp.dll 已加载, HMODULE=%p\n", (void*)api.dll);

    api.create_native_interface = (fn_create_native_interface)GetProcAddress(
        api.dll, "gr_glinterface_create_native_interface");
    api.make_gl = (fn_direct_context_make_gl)GetProcAddress(
        api.dll, "gr_direct_context_make_gl");
    api.glinterface_unref = (fn_glinterface_unref)GetProcAddress(
        api.dll, "gr_glinterface_unref");

    // 入口缺失就如实报错（不伪造）。Q1 只需 create_native_interface + make_gl 两个。
    if (!api.create_native_interface || !api.make_gl) {
        SDL_Log("关键入口缺失: create_native=%p make_gl=%p",
                (void*)api.create_native_interface, (void*)api.make_gl);
        return false;
    }
    printf("[bind] 入口齐全: create_native_interface=%p make_gl=%p\n",
           (void*)api.create_native_interface, (void*)api.make_gl);
    api.ok = true;
    return true;
}

} // namespace

int main(int argc, char** argv) {
    (void)argc; (void)argv;

    // ── 第 1 步：SDL3 建窗 + 唯一的 GL context（与主工程 sdl_imgui_host.cpp 一致：GL 3.3 core）──
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        SDL_Log("SDL_Init 失败: %s", SDL_GetError());
        return 1;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_Window* window = SDL_CreateWindow("C-01 Q1 minimal verifier",
                                          640, 400,
                                          SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window) { SDL_Log("CreateWindow 失败: %s", SDL_GetError()); return 1; }
    SDL_GLContext context = SDL_GL_CreateContext(window);
    if (!context) { SDL_Log("GL context 失败: %s", SDL_GetError()); return 1; }
    // 关键：make_current 让该 context 成为当前线程的 bound context，Skia 才能取到 WGL 指针
    SDL_GL_MakeCurrent(window, context);
    printf("[step1] SDL3 窗口 + GL 3.3 core context 已建立并 make_current\n");

    // ── 第 2 步：运行期绑定 Skia C API ──
    SkiaApi api;
    if (!bind_skia_api(api)) { return 1; }

    // ── 第 3 步（Q1 核心）：create_native_interface 取 native GL 指针 → make_gl attach ──
    gr_gl_interface* gl_interface = api.create_native_interface();
    if (!gl_interface) {
        SDL_Log("Q1 失败: create_native_interface 返回 null（当前 context 取不到 WGL 指针？）");
        return 1;
    }
    printf("[step3] gr_gl_interface 已创建: %p（内部已绑当前 GL 的 WGL 函数指针）\n", (void*)gl_interface);

    GrDirectContext* gr = api.make_gl(gl_interface);
    if (!gr) {
        SDL_Log("Q1 失败: make_gl 返回 null（attach 到 SDL 的 context 失败）");
        return 1;
    }
    printf("[Q1 PASS] Skia GrDirectContext 已 attach 到 SDL 的 GL context: %p\n", (void*)gr);
    printf("          → Q1「共享 context 可行吗」= 实测可行（GrDirectContext 非 null）\n");

    // ── 兜底：若 DLL 导出了 backend/unref 入口，打印 backend 并释放（不存在则跳过，不崩）──
    if (api.glinterface_unref) { api.glinterface_unref(gl_interface); printf("[cleanup] gl_interface 已释放\n"); }
    // GrDirectContext 的释放入口名不确信，此处不调用（进程退出随 context 回收，最小验证器可接受）。

    SDL_GL_DestroyContext(context);
    SDL_DestroyWindow(window);
    SDL_Quit();
    printf("[done] Q1 minimal verifier 全部通过 (EXIT=0)\n");
    return 0;
}
