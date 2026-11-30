#pragma once

// ---------------------------------------------------------------------------
// 玩家侧设置：音量、文本速度、自动播放间隔、跳过策略。
//
// 纯数据 + JSON 持久化，不依赖 ImGui / SDL3，因此编辑器与独立播放器共用同一份实现。
// 读取容错：文件缺失 = 首次运行（静默用默认值）；字段缺失/类型错/越界 = 回落默认值。
// ---------------------------------------------------------------------------

#include <string>
#include <vector>

namespace gal::game {

struct GameSettings {
    float bgm_volume = 0.8f;      // 0..1
    float sfx_volume = 0.9f;      // 0..1
    float voice_volume = 1.0f;    // 0..1
    float text_speed_cps = 45.0f; // 每秒字数，10..120
    float auto_delay_sec = 1.2f;  // 自动播放：一句读完后停留多久，0.3..5
    bool skip_unread = false;     // true=跳过全部；false=只跳已读
    // 窗口模式。fullscreen=true 时忽略 window_*；切回窗口模式用 window_* 恢复尺寸，
    // 这样「全屏 -> 窗口」不会把显示器分辨率当成窗口尺寸。
    bool fullscreen = false;
    int window_width = 1280;      // 窗口像素宽，320..7680
    int window_height = 720;      // 窗口像素高，320..7680
    // 界面语言（BCP-47 风格小写码，如 "zh" / "en"）。只做「选项数据 + 持久化 +
    // 选中态 UI」，字符串翻译待本地化体系落地后接入；未知码回落默认，保证旧
    // settings.json 与手改 JSON 都安全。
    std::string ui_language = "zh";

    // 把越界值夹回合法区间。手工改 JSON / 滑杆输入后必须调用。
    void clamp();

    // 「恢复默认」专用：重置玩法/音视听参数到默认值，但**保留界面语言**。
    // 界面语言是用户偏好（选了 English 不该被恢复默认偷偷改回中文），
    // 与音量/CPS/自动/跳过/显示这类"玩法参数"分开对待。
    static GameSettings reset_preserving_language(const GameSettings& current);

    std::string to_json() const;
    static GameSettings from_json(const std::string& text);

    // 失败时 error 给出原因；文件不存在不算失败（返回默认值 + ok=true）。
    bool save_to_file(const std::string& path, std::string* error) const;
    static GameSettings load_from_file(const std::string& path, std::string* error = nullptr);
};

// 分辨率预设档位（16:9）。设置页的「分辨率」按钮点击后在档位间循环，
// 玩家不必记住具体数字；窗口尺寸另存于 GameSettings::window_width/height。
struct ResolutionPreset {
    int width = 0;
    int height = 0;
};

// 内置档位表（由低到高）：1280×720 → 1600×900 → 1920×1080 → 2560×1440。
const std::vector<ResolutionPreset>& resolution_presets();

// 把 settings.window_* 循环到下一档；当前尺寸不在表里时回到第一档。
// 返回 true 表示尺寸发生变化（宿主据此立即应用窗口尺寸）；单档/无变化返回 false。
bool cycle_resolution(GameSettings& settings);

// 同上，但在调用方给定的候选档位里循环（用于「当前显示器支持的分辨率」）。
// 候选为空时退回内置 resolution_presets()；返回 true 表示尺寸发生变化。
bool cycle_resolution_in(GameSettings& settings,
                         const std::vector<ResolutionPreset>& candidates);

// "1920×1080"。宽高非正时返回空串（调用方回退到普通按钮）。
std::string resolution_label(int width, int height);

// ---------------------------------------------------------------------------
// 界面语言。只做「选项数据 + 持久化 + 选中态」，不承担字符串翻译：
// 将来本地化体系（待办 B-06）落地后，用它返回的 code 去查翻译表即可，
// 选项表本身可继续扩充（加一项 = 加一个 LanguageOption）。
// ---------------------------------------------------------------------------
struct LanguageOption {
    const char* code;       // 落盘用的小写码，如 "zh"
    const char* native;     // 该语言的自称，直接展示给玩家，如 "中文"
};

// 内置界面语言选项（顺序即设置页循环顺序）。首项为默认语言。
const std::vector<LanguageOption>& language_options();

// 默认界面语言码（= language_options().front().code）。
const char* default_ui_language();

// 把任意字符串收敛到合法语言码：命中选项表返回自身，否则返回默认码。
// 手改 JSON / 旧存档里的未知码都在这里兜底。
std::string normalize_ui_language(const std::string& code);

// 把 settings.ui_language 循环到下一个选项；只有一项时返回 false。
bool cycle_ui_language(GameSettings& settings);

} // namespace gal::game
