#pragma once

// ---------------------------------------------------------------------------
// 颜色转换工具（header-only）。
// Theme 的 color 统一按 RGBA(0xRRGGBBAA) 存储，ImGui DrawList 需要 IM_COL32
// 的 0xAABBGGRR 布局。此前 theme_manager / widgets / dialogue_editor_panel /
// node_graph_panel / runtime_stage 各自重复了这段位运算，统一收拢到此处。
//
// 依赖策略：
//   - 纯 IM_COL32 打包函数只返回 std::uint32_t（与 ImU32 同类型，Windows 上均为
//     unsigned int），不依赖 imgui.h，故无 ImGui 依赖的 gal_core（如
//     resource_manager.cpp）也能安全使用。
//   - 需要 ImVec4 的 theme_to_imvec4 仅在能找到 imgui.h 时定义，避免把 ImGui
//     头文件强加给核心层；同时也避免在无 ImGui 的翻译单元里出现 ImVec4 类型。
// ---------------------------------------------------------------------------

#include <cstdint>

#if defined(__has_include)
#  if __has_include("imgui.h")
#    include "imgui.h"
#    define GAL_UTIL_COLOR_HAS_IMGUI 1
#  endif
#endif

namespace gal::util {

// IM_COL32(r, g, b, a) == (a << 24) | (b << 16) | (g << 8) | r。
// 不做范围裁剪，行为与 IM_COL32 宏一致。
inline std::uint32_t rgb_to_imcol32(int r, int g, int b, int a = 255) {
    return (static_cast<std::uint32_t>(a) << 24) |
           (static_cast<std::uint32_t>(b) << 16) |
           (static_cast<std::uint32_t>(g) << 8) |
           static_cast<std::uint32_t>(r);
}

// Theme 的 0xRRGGBBAA -> IM_COL32 的 0xAABBGGRR。
inline std::uint32_t theme_to_imcol32(std::uint32_t rgba) {
    return rgb_to_imcol32(static_cast<int>((rgba >> 24) & 0xFFu),
                          static_cast<int>((rgba >> 16) & 0xFFu),
                          static_cast<int>((rgba >> 8) & 0xFFu),
                          static_cast<int>(rgba & 0xFFu));
}

#ifdef GAL_UTIL_COLOR_HAS_IMGUI
// Theme 的 0xRRGGBBAA -> ImVec4（归一化到 0..1）。
inline ImVec4 theme_to_imvec4(std::uint32_t rgba) {
    const float r = static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f;
    const float g = static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f;
    const float b = static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f;
    const float a = static_cast<float>(rgba & 0xFFu) / 255.0f;
    return ImVec4(r, g, b, a);
}
#endif

} // namespace gal::util
