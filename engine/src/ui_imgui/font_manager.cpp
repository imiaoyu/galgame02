#include "gal/ui_imgui/font_manager.h"

#include <array>
#include <filesystem>
#include <utility>
#include <vector>

namespace gal::ui_imgui {
namespace {

// 候选字体按优先级排列。
// simhei.ttf 故意放在 msyh.ttc 之前：它是单文件 TTF，CJK 字形齐全；
// 而 stb_truetype 对 TTC 集合的支持有限，msyh.ttc 虽可靠默认 index 0
// 取到简体中文字形，但只在没有纯 TTF 时才作为退路使用。
constexpr std::array<const char*, 7> kCandidatePaths{{
    "third_party/fonts/NotoSansCJKsc-Regular.otf", // 相对进程工作目录，用户后续可放入
    "C:/Windows/Fonts/simhei.ttf",
    "C:/Windows/Fonts/msyh.ttc",
    "C:/Windows/Fonts/Deng.ttf",
    "C:/Windows/Fonts/simkai.ttf",
    "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
    "/System/Library/Fonts/PingFang.ttc",
}};

// 合并 ImGui 内置范围与 Galgame 界面额外需要的区段。
// 静态保存，保证传给 AddFontFromFileTTF 的指针在整个进程生命周期内有效。
const std::vector<ImWchar>& glyph_ranges(ImFontAtlas& atlas) {
    static const std::vector<ImWchar> ranges = [&atlas] {
        ImFontGlyphRangesBuilder builder;
        builder.AddRanges(atlas.GetGlyphRangesDefault());
        builder.AddRanges(atlas.GetGlyphRangesChineseSimplifiedCommon());

        // 日文假名、CJK 标点、全角/半角字符。
        const ImWchar extra_ranges[] = {
            0x3040, 0x30FF, // Hiragana + Katakana
            0x3000, 0x303F, // CJK Symbols and Punctuation
            0xFF00, 0xFFEF, // Halfwidth and Fullwidth Forms
            0,
        };
        builder.AddRanges(extra_ranges);

        ImVector<ImWchar> built;
        builder.BuildRanges(&built); // 输出以 0 结尾
        return std::vector<ImWchar>(built.Data, built.Data + built.Size);
    }();
    return ranges;
}

} // namespace

bool FontManager::load(ImGuiIO& io, float font_size) {
    loaded_ = false;
    loaded_path_.clear();

    std::string selected;
    for (const char* path : kCandidatePaths) {
        if (std::filesystem::exists(path)) {
            selected = path;
            break;
        }
    }
    if (selected.empty()) return false;

    ImFont* font = io.Fonts->AddFontFromFileTTF(
        selected.c_str(), font_size, nullptr, glyph_ranges(*io.Fonts).data());
    if (font == nullptr) return false;

    // 纹理数据由 backend 的字体初始化流程负责构建，此处无需手动调用。
    io.FontDefault = font;
    loaded_path_ = std::move(selected);
    loaded_ = true;
    return true;
}

} // namespace gal::ui_imgui
