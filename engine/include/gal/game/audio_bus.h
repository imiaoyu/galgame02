#pragma once

// ---------------------------------------------------------------------------
// 音频总线：基于 SDL3 audio 的 BGM / SFX / voice 通道管理。
//   - 头文件不暴露 SDL3 类型（PImpl），不引用 ImGui
//   - 资源文件缺失时静默降级：记录 last_error、返回 false，绝不崩溃
//   - consume() 每帧消费 StoryRunner 的 AudioCommand 队列
// ---------------------------------------------------------------------------

#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace gal::game {

class ResourceManager;
struct AudioCommand;

// ---------------------------------------------------------------------------
// BGM 交叉淡出（crossfade）的纯音量曲线函数。
//   头文件内联实现，不依赖 SDL3，便于在无音频设备的环境（如 gal_engine_tests，
//   只链接不含 SDL 的 gal_core）里对淡入/淡出曲线做单元断言。
//   语义：elapsed_ms = 0 -> 0.0（淡入起点 / 淡出终点），
//         elapsed_ms >= fade_ms -> 1.0（淡入终点 / 淡出起点），
//         中间线性过渡。fade_ms <= 0 视为硬切（直接返回 1.0）。
// ---------------------------------------------------------------------------
inline float crossfade_gain(float elapsed_ms, float fade_ms) {
    if (!(fade_ms > 0.0f)) {
        return 1.0f; // 无淡入：立即到达目标音量（硬切语义）
    }
    // NaN 归一到起点，负数已过起点，统一 clamp 到 [0,1]。
    const float t = elapsed_ms / fade_ms;
    if (std::isnan(t)) {
        return 0.0f;
    }
    if (t <= 0.0f) {
        return 0.0f;
    }
    if (t >= 1.0f) {
        return 1.0f;
    }
    return t;
}

// 交叉淡出默认时长（毫秒）：新 BGM 淡入 + 旧 BGM 淡出的重叠时间。
inline constexpr float kDefaultBgmCrossfadeMs = 1500.0f;

class AudioBus {
public:
    AudioBus();
    ~AudioBus();

    AudioBus(const AudioBus&) = delete;
    AudioBus& operator=(const AudioBus&) = delete;

    // 初始化 SDL 音频子系统并打开默认播放设备；失败返回 false。
    bool init();
    void shutdown();

    // 播放文件；文件缺失 / 加载失败时只记录状态并返回 false。
    bool play(const std::string& channel, const std::string& file_path, bool loop);
    // 交叉淡出播放：新流淡入的同时旧流淡出，重叠 fade_ms 毫秒后回收旧流。
    // fade_ms <= 0 退化为硬切（等价 play）。channel 仍复用原通道音量。
    bool play_crossfade(const std::string& channel, const std::string& file_path,
                        bool loop, float fade_ms = kDefaultBgmCrossfadeMs);
    // BGM 专用语义入口，默认 1500ms 交叉淡出，消除切曲硬切。
    bool play_bgm_crossfade(const std::string& resource_path, bool loop = true,
                            float fade_ms = kDefaultBgmCrossfadeMs);
    void stop(const std::string& channel);
    void pause(const std::string& channel);
    void set_volume(const std::string& channel, float volume01);

    // BGM 交叉淡出时长（毫秒）可设置：consume() 的剧情切曲走这个时长而非固定 1500ms。
    // 默认 kDefaultBgmCrossfadeMs（1500ms）向后兼容；设为 <= 0 = 硬切（无淡入淡出）。
    // 编辑器界面设计面板的滑杆经 set_bgm_crossfade_ms 即时写入，下一次切 BGM 即生效。
    void set_bgm_crossfade_ms(float ms);
    float bgm_crossfade_ms() const;

    // 处理 StoryRunner 指令队列，resource_id 经 ResourceManager 解析。
    void consume(const std::vector<AudioCommand>& commands, const ResourceManager& resources);

    // 每帧调用：仅用于 MP3 BGM 的循环续喂。SDL3 没有 stream loop API，
    // 需要在主循环里每帧调用一次，检测缓冲将尽时把 PCM 再写入一遍。
    void tick();

    bool available() const;
    std::string last_error() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace gal::game
