#include "gal/game/game_settings.h"

#include "gal/core/json.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <utility>

namespace gal::game {

namespace {

float clampf(float value, float lo, float hi) {
    if (std::isnan(value)) return lo;
    return value < lo ? lo : (value > hi ? hi : value);
}

float read_number(const gal::core::Json& root, const char* key, float fallback) {
    const gal::core::Json* value = root.find(key);
    if (value == nullptr || value->type != gal::core::Json::Type::Number) return fallback;
    return static_cast<float>(value->number);
}

bool read_bool(const gal::core::Json& root, const char* key, bool fallback) {
    const gal::core::Json* value = root.find(key);
    if (value == nullptr || value->type != gal::core::Json::Type::Bool) return fallback;
    return value->boolean;
}

// JSON 数字是 double；窗口尺寸是整数，四舍五入后由 clamp() 收敛到合法区间。
int read_int(const gal::core::Json& root, const char* key, int fallback) {
    const gal::core::Json* value = root.find(key);
    if (value == nullptr || value->type != gal::core::Json::Type::Number) return fallback;
    if (!std::isfinite(value->number)) return fallback;
    // 先把 double 夹进 int 安全区间，避免手改 JSON 写 1e300 时 static_cast<int> 未定义。
    const double bounded = value->number < -1.0e9 ? -1.0e9
                          : (value->number > 1.0e9 ? 1.0e9 : value->number);
    return static_cast<int>(std::lround(bounded));
}

int clamp_int(int value, int lo, int hi) {
    return value < lo ? lo : (value > hi ? hi : value);
}

// JSON 字符串字段；缺失或类型错返回 fallback，与 read_number/read_bool 同一套容错。
std::string read_string(const gal::core::Json& root, const char* key,
                        const std::string& fallback) {
    const gal::core::Json* value = root.find(key);
    if (value == nullptr || value->type != gal::core::Json::Type::String) return fallback;
    return value->text;
}

} // namespace

void GameSettings::clamp() {
    bgm_volume = clampf(bgm_volume, 0.0f, 1.0f);
    sfx_volume = clampf(sfx_volume, 0.0f, 1.0f);
    voice_volume = clampf(voice_volume, 0.0f, 1.0f);
    text_speed_cps = clampf(text_speed_cps, 10.0f, 120.0f);
    auto_delay_sec = clampf(auto_delay_sec, 0.3f, 5.0f);
    // 尺寸上限给到 8K；下限防止手改 JSON 写出 0×0 这种「窗口一条线」。
    window_width = clamp_int(window_width, 320, 7680);
    window_height = clamp_int(window_height, 320, 7680);
    // 未知语言码（手改 JSON / 未来精简了选项表）回落默认，绝不带着脏值落盘。
    ui_language = normalize_ui_language(ui_language);
}

GameSettings GameSettings::reset_preserving_language(const GameSettings& current) {
    // 「恢复默认」：玩法/音视听参数回到默认值，但**保留界面语言**。
    // 界面语言是用户偏好（选了 English 不该被恢复默认偷偷改回中文），
    // 与音量/CPS/自动/跳过/显示这类"玩法参数"分开对待。
    GameSettings reset{};                 // 全默认（ui_language 也是默认 "zh"）
    reset.ui_language = current.ui_language; // 只把当前语言带回来
    // 语言码经 clamp 归一化，保证即使当前值是手改的脏码也回落默认。
    reset.clamp();
    return reset;
}

std::string GameSettings::to_json() const {
    gal::core::Json root = gal::core::Json::object();
    root.set("version", gal::core::Json::from_number(1.0));
    root.set("bgm_volume", gal::core::Json::from_number(static_cast<double>(bgm_volume)));
    root.set("sfx_volume", gal::core::Json::from_number(static_cast<double>(sfx_volume)));
    root.set("voice_volume", gal::core::Json::from_number(static_cast<double>(voice_volume)));
    root.set("text_speed_cps", gal::core::Json::from_number(static_cast<double>(text_speed_cps)));
    root.set("auto_delay_sec", gal::core::Json::from_number(static_cast<double>(auto_delay_sec)));
    root.set("skip_unread", gal::core::Json::from_bool(skip_unread));
    root.set("fullscreen", gal::core::Json::from_bool(fullscreen));
    root.set("window_width", gal::core::Json::from_number(static_cast<double>(window_width)));
    root.set("window_height", gal::core::Json::from_number(static_cast<double>(window_height)));
    root.set("ui_language", gal::core::Json::string(ui_language));
    return gal::core::json_dump(root);
}

GameSettings GameSettings::from_json(const std::string& text) {
    GameSettings settings;
    gal::core::Json root;
    std::string error;
    if (!gal::core::JsonParser::parse(text, &root, &error)) return settings;
    if (root.type != gal::core::Json::Type::Object) return settings;

    settings.bgm_volume = read_number(root, "bgm_volume", settings.bgm_volume);
    settings.sfx_volume = read_number(root, "sfx_volume", settings.sfx_volume);
    settings.voice_volume = read_number(root, "voice_volume", settings.voice_volume);
    settings.text_speed_cps = read_number(root, "text_speed_cps", settings.text_speed_cps);
    settings.auto_delay_sec = read_number(root, "auto_delay_sec", settings.auto_delay_sec);
    settings.skip_unread = read_bool(root, "skip_unread", settings.skip_unread);
    // 老设置文件没有这三个字段：保持默认，向后兼容。
    settings.fullscreen = read_bool(root, "fullscreen", settings.fullscreen);
    settings.window_width = read_int(root, "window_width", settings.window_width);
    settings.window_height = read_int(root, "window_height", settings.window_height);
    // 老设置文件没有 ui_language：保持默认（中文），向后兼容。
    settings.ui_language = read_string(root, "ui_language", settings.ui_language);
    settings.clamp();
    return settings;
}

bool GameSettings::save_to_file(const std::string& path, std::string* error) const {
    std::error_code ec;
    const std::filesystem::path file_path = std::filesystem::u8path(path);
    if (file_path.has_parent_path()) {
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    std::ofstream out(file_path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error != nullptr) *error = "无法写入设置文件: " + path;
        return false;
    }
    out << to_json();
    if (!out) {
        if (error != nullptr) *error = "写入设置文件失败: " + path;
        return false;
    }
    return true;
}

GameSettings GameSettings::load_from_file(const std::string& path, std::string* error) {
    const std::filesystem::path file_path = std::filesystem::u8path(path);
    std::error_code ec;
    if (!std::filesystem::exists(file_path, ec)) return GameSettings{}; // 首次运行

    std::ifstream in(file_path, std::ios::binary);
    if (!in) {
        if (error != nullptr) *error = "无法读取设置文件: " + path;
        return GameSettings{};
    }
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return from_json(buffer.str());
}

const std::vector<ResolutionPreset>& resolution_presets() {
    // 函数内 static：首次调用才构造，无跨 TU 初始化顺序问题。
    static const std::vector<ResolutionPreset> presets = {
        {1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}};
    return presets;
}

bool cycle_resolution_in(GameSettings& settings,
                         const std::vector<ResolutionPreset>& candidates) {
    // 候选为空时退回内置档位表，保证调用方传「显示器不支持任何模式」也能循环。
    const std::vector<ResolutionPreset>& list =
        candidates.empty() ? resolution_presets() : candidates;
    if (list.empty()) return false;
    // 定位当前档位；不在表里（手改 JSON / 旧默认 1280×720 之外的尺寸）时从第一档开始。
    std::size_t next = 0;
    for (std::size_t i = 0; i < list.size(); ++i) {
        if (list[i].width == settings.window_width
            && list[i].height == settings.window_height) {
            next = (i + 1) % list.size();
            break;
        }
    }
    const int width = list[next].width;
    const int height = list[next].height;
    if (width == settings.window_width && height == settings.window_height) return false;
    settings.window_width = width;
    settings.window_height = height;
    return true;
}

bool cycle_resolution(GameSettings& settings) {
    return cycle_resolution_in(settings, resolution_presets());
}

std::string resolution_label(int width, int height) {
    if (width <= 0 || height <= 0) return std::string();
    // U+00D7 乘号，与商业 galgame 的「1920×1080」写法一致。
    return std::to_string(width) + "×" + std::to_string(height);
}

const std::vector<LanguageOption>& language_options() {
    // 函数内 static：稳定的引用与顺序，后续加语言=在这里加一项。
    static const std::vector<LanguageOption> options = {
        {"zh", "中文"},
        {"en", "English"},
    };
    return options;
}

const char* default_ui_language() {
    const std::vector<LanguageOption>& options = language_options();
    return options.empty() ? "zh" : options.front().code;
}

std::string normalize_ui_language(const std::string& code) {
    const std::vector<LanguageOption>& options = language_options();
    for (const LanguageOption& option : options) {
        if (code == option.code) return code;
    }
    return std::string(default_ui_language());
}

bool cycle_ui_language(GameSettings& settings) {
    const std::vector<LanguageOption>& options = language_options();
    if (options.size() < 2) return false;
    std::size_t next = 0;
    for (std::size_t i = 0; i < options.size(); ++i) {
        if (settings.ui_language == options[i].code) {
            next = (i + 1) % options.size();
            break;
        }
    }
    // normalize 已保证 ui_language 一定命中表里某项；万一没命中（不应发生）就回到首项。
    const std::string target = options[next].code;
    if (target == settings.ui_language) return false;
    settings.ui_language = target;
    return true;
}

} // namespace gal::game
