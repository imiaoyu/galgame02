#include "gal/game/window_mode.h"

#include <algorithm>
#include <vector>

namespace gal::game {

void apply_window_mode(SDL_Window* window, const GameSettings& settings, bool recenter) {
    if (window == nullptr) return;

    const bool want_fullscreen = settings.fullscreen;
    const bool is_fullscreen = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    if (want_fullscreen != is_fullscreen) {
        SDL_SetWindowFullscreen(window, want_fullscreen);
    }
    // 全屏时 SDL 报告的逻辑尺寸是显示器分辨率：若拿来当窗口尺寸，切回窗口会撑满整屏。
    if (want_fullscreen) return;

    int width = 0;
    int height = 0;
    SDL_GetWindowSize(window, &width, &height);
    const bool resized = width != settings.window_width || height != settings.window_height;
    if (resized) {
        // 只恢复窗口尺寸；此时一定处于窗口模式，不会与全屏状态打架。
        SDL_SetWindowSize(window, settings.window_width, settings.window_height);
    }
    // 尺寸变化后或启动时明确要求居中；音量等无关回调不会把玩家挪过的窗口拉回中间。
    if (resized || recenter) {
        SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    }
}

// ---------------------------------------------------------------------------
// 列出当前显示器支持的分辨率（供设置页「分辨率」选择）。
//
// 只做「枚举 + 去重 + 降序排序」这一件与 SDL 相关的事；怎么循环、怎么落盘
// 仍走 game_settings.cpp 的 cycle_resolution_in / window_*，不另起一套窗口逻辑。
// 枚举不到（SDL 失败 / 无显示器）时返回空表，调用方回退到内置 resolution_presets()。
// ---------------------------------------------------------------------------
std::vector<ResolutionPreset> supported_display_modes() {
    std::vector<ResolutionPreset> modes;
    SDL_DisplayID display = SDL_GetPrimaryDisplay();
    if (display == 0) return modes;

    // full_modes=true：全屏可用的所有模式（不只是桌面当前模式）。
    int count = 0;
    SDL_DisplayMode** sdl_modes = SDL_GetFullscreenDisplayModes(display, &count);
    if (sdl_modes == nullptr || count <= 0) return modes;

    modes.reserve(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i) {
        const SDL_DisplayMode* mode = sdl_modes[i];
        if (mode == nullptr || mode->w <= 0 || mode->h <= 0) continue;
        modes.push_back({mode->w, mode->h});
    }
    SDL_free(sdl_modes);

    // 去重（同分辨率可能因不同刷新率出现多次）。
    std::sort(modes.begin(), modes.end(),
              [](const ResolutionPreset& a, const ResolutionPreset& b) {
                  if (a.width != b.width) return a.width > b.width;
                  return a.height > b.height;
              });
    modes.erase(std::unique(modes.begin(), modes.end(),
                            [](const ResolutionPreset& a, const ResolutionPreset& b) {
                                return a.width == b.width && a.height == b.height;
                            }),
                modes.end());
    return modes;
}

} // namespace gal::game