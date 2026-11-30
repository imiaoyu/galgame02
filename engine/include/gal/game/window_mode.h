#pragma once

// 按 GameSettings 应用窗口模式（全屏 / 窗口尺寸 / 居中）。
// 编辑器与播放器共用这一份实现——两者各自持有 SDL_Window*，但"怎么把设置落到
// 窗口上"是同一件事，放在 game 层（已依赖 SDL，如 audio_bus）供两端复用，
// 避免 player_app.cpp 与 editor_app.cpp 各抄一份逻辑（此前就是重复的）。
//
// game_settings.h 本身不依赖 SDL；本头文件才引入 SDL，故不进 gal_core，
// 只进 GAL_RUNTIME_SOURCES（编辑器 + 播放器都链接）。

#include "gal/game/game_settings.h"

#include <SDL3/SDL_video.h>

#include <vector>

namespace gal::game {

// 幂等：只有窗口当前状态与设置真的不一致时才调用 SDL。
//   - fullscreen：与目标不同才 SDL_SetWindowFullscreen；进入全屏后直接返回，
//     绝不用全屏的逻辑尺寸去 SetWindowSize（否则切回窗口会撑满整屏）。
//   - 窗口尺寸：与设置不同才 SDL_SetWindowSize。
//   - recenter=true（启动时）或发生了尺寸变化才居中；音量拖动等无关回调
//     不会把玩家手动拖出来的窗口每帧顶回中间。
void apply_window_mode(SDL_Window* window, const GameSettings& settings,
                       bool recenter = false);

// 列出当前显示器支持的全屏分辨率（去重 + 按像素数降序）。
// 供设置页「分辨率」选择使用：候选非空时用 cycle_resolution_in(candidates) 循环，
// 为空（SDL 枚举失败 / 无显示器）时调用方回退到内置 resolution_presets()。
// 与 apply_window_mode 同样只进 GAL_RUNTIME_SOURCES（依赖 SDL）。
std::vector<ResolutionPreset> supported_display_modes();

} // namespace gal::game