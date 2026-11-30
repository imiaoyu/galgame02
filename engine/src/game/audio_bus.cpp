#include "gal/game/audio_bus.h"

// SDL3 3.2.0 实际 API（与 SDL2 差异较大，已按本地头文件核实）：
//   SDL_Init / SDL_QuitSubSystem / SDL_GetError
//   SDL_OpenAudioDevice(devid, spec) / SDL_CloseAudioDevice
//   SDL_GetAudioDeviceFormat / SDL_CreateAudioStream / SDL_BindAudioStream
//   SDL_PutAudioStreamData / SDL_SetAudioStreamGain / SDL_ResumeAudioStreamDevice
//   SDL_LoadWAV / SDL_free
// SDL3 没有 SDL_SetAudioStreamLooping；WAV 的 loop 仅记录意图，MP3 由 AudioBus::tick() 续喂实现循环。
#include <SDL3/SDL.h>

// dr_mp3 v0.7.5 的实现宏实际为 DR_MP3_IMPLEMENTATION（注意中间的下划线）。
// 只在audio_bus.cpp 这一个翻译单元里展开实现；用 warning push/pop 隔离第三方 C 代码的告警。
#ifdef _MSC_VER
#pragma warning(push, 0)
#endif
#define DR_MP3_IMPLEMENTATION
#include "dr_libs/dr_mp3.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <deque>
#include <fstream>
#include <map>
#include <utility>
#include <vector>

#include "gal/game/resource_manager.h"
#include "gal/game/story_runner.h"
#include "gal/util/path_util.h"
#include "gal/util/string_util.h"

namespace gal::game {

// 文件可读性判断统一使用公共实现，消除本文件的重复定义。
using gal::util::is_readable_file;

namespace {

struct Channel {
    SDL_AudioStream* stream = nullptr;
    Uint8* wav_data = nullptr;   // SDL_LoadWAV 分配，必须由 SDL_free 释放
    Uint32 wav_bytes = 0;
    std::vector<drmp3_int16> mp3_pcm; // MP3 解码后的交错 s16 PCM，循环时复用
    bool is_mp3 = false;         // 区分 WAV / MP3 播放路径
    float volume = 1.0f;
    bool playing = false;
    bool paused = false;
    bool loop = false;           // SDL3 无 stream loop API，MP3 由 tick() 续喂实现
    std::string file_path;
    // 交叉淡入状态：fade_ms > 0 表示本通道当前正在淡入。
    // stream 实际增益 = volume * crossfade_gain(elapsed, fade_ms)，由 tick() 逐步推进。
    float fade_ms = 0.0f;
    Uint32 fade_start_ms = 0;
};

bool is_mp3_path(const std::string& path) {
    static const std::string ext = ".mp3";
    if (path.size() < ext.size()) {
        return false;
    }
    std::string tail = path.substr(path.size() - ext.size());
    for (char& c : tail) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return tail == ext;
}

float clamp01(float value) {
    // NaN 仍归一到 0（保持原有语义）；常规区间限制改用标准库 std::clamp。
    if (std::isnan(value)) {
        return 0.0f;
    }
    return std::clamp(value, 0.0f, 1.0f);
}

// 交叉淡出期间正在淡出的旧流：与通道解耦，独立按时间步进增益，到点后回收。
//   - 音频设备侧它仍是绑定在 device 上的独立 stream，SDL3 自动与淡入的新流混音。
//   - gain_start 为淡出开始瞬间的实际增益（通常是通道 volume，也可能上次淡入未走完），
//     实际增益 = gain_start * (1 - crossfade_gain(elapsed, fade_ms))，保证从当前值平滑落到 0。
struct FadeOut {
    SDL_AudioStream* stream = nullptr;
    Uint8* wav_data = nullptr;
    std::vector<drmp3_int16> mp3_pcm;
    bool is_mp3 = false;
    bool loop = false;
    float gain_start = 1.0f;
    float fade_ms = 0.0f;
    Uint32 start_ms = 0;
};

// 设备未就绪时挂起的 BGM 交叉淡出请求。用队列（而非单槽）保存：
// 开场连切多首 BGM 时每一条都会被保留，设备就绪后按序补发，绝不静默丢曲。
struct PendingCrossfade {
    std::string path;
    bool loop = true;
    float fade_ms = kDefaultBgmCrossfadeMs;
};

} // namespace

struct AudioBus::Impl {
    SDL_AudioDeviceID device = 0;
    SDL_AudioSpec device_spec{};
    bool subsystem_ready = false;
    std::string last_error;
    std::map<std::string, Channel> channels;
    std::vector<FadeOut> fade_outs; // 交叉淡出中正在淡出的旧流，到点后回收
    // 设备未就绪时挂起的交叉淡出请求队列，tick() 里设备可用后按序补发。
    std::deque<PendingCrossfade> pending_crossfades;
    // BGM 交叉淡出时长（毫秒），可由编辑器界面设计面板的滑杆即时设置。
    // 默认 kDefaultBgmCrossfadeMs；consume() 的剧情切曲用它而非固定值。
    float bgm_crossfade_ms = kDefaultBgmCrossfadeMs;

    Channel* find(const std::string& name) {
        const auto it = channels.find(name);
        return it == channels.end() ? nullptr : &it->second;
    }

    Channel& ensure(const std::string& name) {
        return channels[name];
    }

    // 只释放"硬停止"的通道资源（stop / shutdown 路径，不做淡出）。
    void clear_channel(Channel& channel) {
        if (channel.stream) {
            SDL_UnbindAudioStream(channel.stream);
            SDL_DestroyAudioStream(channel.stream);
            channel.stream = nullptr;
        }
        if (channel.wav_data) {
            SDL_free(channel.wav_data);
            channel.wav_data = nullptr;
        }
        channel.wav_bytes = 0;
        std::vector<drmp3_int16>().swap(channel.mp3_pcm); // 释放解码缓冲
        channel.is_mp3 = false;
        channel.playing = false;
        channel.paused = false;
        channel.loop = false;
        channel.fade_ms = 0.0f;
        channel.file_path.clear();
    }

    // 交叉淡出路径：不销毁旧流，而是把它挪进 fade_outs，由 tick() 淡出到 0 后回收。
    // 通道本身被重置为"空"，等待新流写入。
    void retire_channel_to_fadeout(Channel& channel, float fade_ms) {
        FadeOut out;
        out.stream = channel.stream;
        out.wav_data = channel.wav_data;
        out.mp3_pcm = std::move(channel.mp3_pcm);
        out.is_mp3 = channel.is_mp3;
        out.loop = channel.loop;
        // 淡出起点用当前实际增益：若上次淡入未走完，从这里继续平滑落到 0。
        out.gain_start = channel.volume;
        if (channel.stream && channel.fade_ms > 0.0f) {
            const float elapsed = static_cast<float>(SDL_GetTicks() - channel.fade_start_ms);
            out.gain_start = channel.volume * crossfade_gain(elapsed, channel.fade_ms);
        }
        out.fade_ms = fade_ms;
        out.start_ms = SDL_GetTicks();
        if (out.stream) {
            fade_outs.push_back(std::move(out));
        } else {
            if (out.wav_data) {
                SDL_free(out.wav_data);
            }
        }
        channel.stream = nullptr;
        channel.wav_data = nullptr;
        channel.wav_bytes = 0;
        std::vector<drmp3_int16>().swap(channel.mp3_pcm);
        channel.is_mp3 = false;
        channel.playing = false;
        channel.paused = false;
        channel.loop = false;
        channel.fade_ms = 0.0f;
        channel.file_path.clear();
    }

    // 回收已完成淡出的旧流。
    void finish_fadeout(size_t index) {
        FadeOut& out = fade_outs[index];
        if (out.stream) {
            SDL_UnbindAudioStream(out.stream);
            SDL_DestroyAudioStream(out.stream);
            out.stream = nullptr;
        }
        if (out.wav_data) {
            SDL_free(out.wav_data);
            out.wav_data = nullptr;
        }
        std::vector<drmp3_int16>().swap(out.mp3_pcm);
    }

    // MP3 播放路径：dr_mp3 解码为 s16 PCM，SDL AudioStream 负责重采样/转换到设备格式。
    // fade_ms > 0 时新流从 0 增益淡入（交叉淡出的一半）。
    bool play_mp3(Channel& state, const std::string& path, bool loop, float fade_ms = 0.0f) {
        // drmp3_init_file 内部用 fopen，中文路径在 Windows 上直接失败。
        // 与 texture_manager 同样的教训：这里改为自己按 UTF-8 读进内存再解码。
        std::vector<unsigned char> file_bytes;
        if (!gal::util::read_file_bytes(path, &file_bytes) || file_bytes.empty()) {
            last_error = "MP3 读取失败，静默播放: " + path;
            SDL_Log("%s", last_error.c_str());
            return false;
        }

        drmp3 mp3;
        bool opened = drmp3_init_memory(&mp3, file_bytes.data(), file_bytes.size(), NULL);
        if (!opened) {
            // 兜底：内存解码失败时再试一次文件接口（纯 ASCII 路径下它更宽松）。
            opened = drmp3_init_file(&mp3, path.c_str(), NULL);
        }
        if (!opened) {
            last_error = "MP3 打开失败，静默播放: " + path;
            SDL_Log("%s", last_error.c_str());
            return false;
        }

        const drmp3_uint64 frames = drmp3_get_pcm_frame_count(&mp3);
        const unsigned channels = mp3.channels;
        const unsigned sample_rate = mp3.sampleRate;
        if (frames == 0 || channels == 0 || sample_rate == 0) {
            drmp3_uninit(&mp3);
            last_error = "MP3 头信息无效，静默播放: " + path;
            return false;
        }

        std::vector<drmp3_int16> pcm;
        try {
            pcm.resize(static_cast<size_t>(frames) * channels);
        } catch (...) {
            drmp3_uninit(&mp3);
            last_error = "MP3 解码缓冲分配失败，静默播放: " + path;
            return false;
        }
        const drmp3_uint64 decoded = drmp3_read_pcm_frames_s16(&mp3, frames, pcm.data());
        drmp3_uninit(&mp3);
        if (decoded == 0) {
            last_error = "MP3 解码失败，静默播放: " + path;
            return false;
        }
        if (decoded < frames) {
            pcm.resize(static_cast<size_t>(decoded) * channels);
        }

        // 素材实测为 44100Hz / stereo，dr_mp3 输出的正好是 16-bit stereo 44100。
        // 这里仍按文件原生格式创建 stream，SDL 负责与设备格式对齐，避免非标素材错位。
        SDL_AudioSpec src_spec{};
        src_spec.format = SDL_AUDIO_S16;
        src_spec.channels = static_cast<int>(channels);
        src_spec.freq = static_cast<int>(sample_rate);

        SDL_AudioStream* stream = SDL_CreateAudioStream(&src_spec, &device_spec);
        if (!stream) {
            last_error = std::string("创建 MP3 音频流失败，静默播放: ") + SDL_GetError();
            return false;
        }
        if (!SDL_BindAudioStream(device, stream)) {
            SDL_DestroyAudioStream(stream);
            last_error = std::string("绑定 MP3 音频流失败，静默播放: ") + SDL_GetError();
            return false;
        }
        const int bytes = static_cast<int>(pcm.size() * sizeof(drmp3_int16));
        if (bytes <= 0 || !SDL_PutAudioStreamData(stream, pcm.data(), bytes)) {
            SDL_UnbindAudioStream(stream);
            SDL_DestroyAudioStream(stream);
            last_error = std::string("写入 MP3 音频流失败，静默播放: ") + SDL_GetError();
            return false;
        }

        // 淡入起点：交叉淡出时新流从 0 增益起播，由 tick() 逐步升到通道音量。
        const float start_gain = state.fade_ms > 0.0f
                                     ? Impl::fade_in_gain(state.volume, 0.0f, state.fade_ms)
                                     : state.volume;
        SDL_SetAudioStreamGain(stream, start_gain);
        SDL_ResumeAudioStreamDevice(stream);

        state.stream = stream;
        state.mp3_pcm = std::move(pcm);
        state.is_mp3 = true;
        state.playing = true;
        state.paused = false;
        state.loop = loop;
        state.file_path = path;
        last_error.clear();
        return true;
    }

    // WAV 淡入起点的公共处理：把通道当前正在播的旧流转为淡出（交叉淡出），
    // 或直接硬停（fade_ms <= 0）。返回是否需要继续走"加载新流"流程。
    void begin_fade_in(Channel& state, float fade_ms) {
        if (fade_ms > 0.0f) {
            retire_channel_to_fadeout(state, fade_ms);
            state.fade_ms = fade_ms;
            state.fade_start_ms = SDL_GetTicks();
        } else {
            state.fade_ms = 0.0f;
        }
    }

    // 通道/旧流的淡入淡出目标增益（纯曲线，便于单测复用同一条 crossfade_gain）。
    static float fade_in_gain(float volume, float elapsed_ms, float fade_ms) {
        return volume * crossfade_gain(elapsed_ms, fade_ms);
    }
    static float fade_out_gain(float gain_start, float elapsed_ms, float fade_ms) {
        return gain_start * (1.0f - crossfade_gain(elapsed_ms, fade_ms));
    }
};

AudioBus::AudioBus() : impl_(std::make_unique<Impl>()) {}

AudioBus::~AudioBus() {
    shutdown();
}

bool AudioBus::init() {
    if (impl_->subsystem_ready && impl_->device != 0) {
        return true;
    }

    if (!SDL_Init(SDL_INIT_AUDIO)) {
        impl_->last_error = std::string("SDL 音频子系统初始化失败: ") + SDL_GetError();
        return false;
    }
    impl_->subsystem_ready = true;

    impl_->device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
    if (impl_->device == 0) {
        impl_->last_error = std::string("打开默认音频设备失败: ") + SDL_GetError();
        return false;
    }

    int sample_frames = 0;
    if (!SDL_GetAudioDeviceFormat(impl_->device, &impl_->device_spec, &sample_frames)) {
        impl_->last_error = std::string("读取设备格式失败，使用保守默认值: ") + SDL_GetError();
        impl_->device_spec.format = SDL_AUDIO_S16;
        impl_->device_spec.channels = 2;
        impl_->device_spec.freq = 44100;
    }

    impl_->last_error.clear();
    return true;
}

void AudioBus::shutdown() {
    for (auto& entry : impl_->channels) {
        impl_->clear_channel(entry.second);
    }
    impl_->channels.clear();
    // 回收尚未淡完的旧流，避免关闭设备时残留未释放的 stream / WAV 缓冲。
    for (size_t i = 0; i < impl_->fade_outs.size(); ++i) {
        impl_->finish_fadeout(i);
    }
    impl_->fade_outs.clear();
    impl_->pending_crossfades.clear();

    if (impl_->device != 0) {
        SDL_CloseAudioDevice(impl_->device);
        impl_->device = 0;
    }
    if (impl_->subsystem_ready) {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        impl_->subsystem_ready = false;
    }
}

bool AudioBus::play(const std::string& channel, const std::string& file_path, bool loop) {
    return play_crossfade(channel, file_path, loop, 0.0f); // 默认硬切，保持原行为
}

bool AudioBus::play_crossfade(const std::string& channel, const std::string& file_path,
                              bool loop, float fade_ms) {
    if (!available()) {
        // 设备未就绪：BGM 交叉淡出请求入队挂起，tick() 里设备可用后按序重试。
        // 用队列而非单槽，开场连切多首 BGM 时每一条都会被保留补发，绝不静默丢曲。
        if (fade_ms > 0.0f) {
            PendingCrossfade req;
            req.loop = loop;
            req.fade_ms = fade_ms;
            req.path = file_path;
            impl_->pending_crossfades.push_back(std::move(req));
        }
        impl_->last_error = "音频设备不可用，静默播放: " + file_path;
        SDL_Log("%s", impl_->last_error.c_str());
        return false;
    }

    Channel& state = impl_->ensure(channel);
    // 交叉淡出：旧流转入 fade_outs 继续淡出；硬切（fade_ms<=0）：立即释放旧流。
    impl_->begin_fade_in(state, fade_ms);

    if (!is_readable_file(file_path)) {
        state.file_path = file_path;
        state.loop = loop;
        impl_->last_error = "资源缺失，静默播放: " + file_path;
        SDL_Log("%s", impl_->last_error.c_str());
        return false;
    }

    // MP3 走 dr_mp3 解码路径；其它扩展名仍走原有 SDL_LoadWAV 逻辑。
    if (is_mp3_path(file_path)) {
        return impl_->play_mp3(state, file_path, loop, fade_ms);
    }

    SDL_AudioSpec wav_spec{};
    Uint8* data = nullptr;
    Uint32 bytes = 0;
    // ★ WAV 此前走 SDL_LoadWAV(path.c_str())（窄字符，内部 fopen），中文文件名在 Windows
    //   直接失败——和纹理当年踩的中文路径坑同类。MP3 早已改为 read_file_bytes（u8path 宽字符
    //   安全）读内存 + drmp3_init_memory，WAV 漏了。现仿 MP3：read_file_bytes 读内存 +
    //   SDL_IOFromMem + SDL_LoadWAV_IO，绕开窄字符路径限制。SDL_LoadWAV_IO 传 closeio=true
    //   由它释放 IOStream；data 仍由 SDL_free 释放（SDL_LoadWAV_IO 分配）。
    // ★ 同时补 SDL_Log 上报：此前这些失败只写 last_error 而它无人读取，静默吞掉，用户不知
    //   BGM/音效为何没声音。MP3 路径早有 SDL_Log，WAV 路径漏了，现补齐。
    std::vector<unsigned char> wav_bytes;
    if (!gal::util::read_file_bytes(file_path, &wav_bytes) || wav_bytes.empty()) {
        impl_->last_error = "WAV 读取失败，静默播放: " + file_path;
        SDL_Log("%s", impl_->last_error.c_str());
        return false;
    }
    SDL_IOStream* wav_io = SDL_IOFromMem(wav_bytes.data(), wav_bytes.size());
    if (wav_io == nullptr) {
        impl_->last_error = std::string("WAV 内存流创建失败，静默播放: ") + SDL_GetError();
        SDL_Log("%s", impl_->last_error.c_str());
        return false;
    }
    if (!SDL_LoadWAV_IO(wav_io, true, &wav_spec, &data, &bytes)) {
        impl_->last_error = std::string("WAV 加载失败，静默播放: ") + SDL_GetError();
        SDL_Log("%s", impl_->last_error.c_str());
        return false;
    }

    SDL_AudioStream* stream = SDL_CreateAudioStream(&wav_spec, &impl_->device_spec);
    if (!stream) {
        SDL_free(data);
        impl_->last_error = std::string("创建音频流失败，静默播放: ") + SDL_GetError();
        return false;
    }
    if (!SDL_BindAudioStream(impl_->device, stream)) {
        SDL_DestroyAudioStream(stream);
        SDL_free(data);
        impl_->last_error = std::string("绑定音频流失败，静默播放: ") + SDL_GetError();
        return false;
    }
    if (!SDL_PutAudioStreamData(stream, data, static_cast<int>(bytes))) {
        SDL_UnbindAudioStream(stream);
        SDL_DestroyAudioStream(stream);
        SDL_free(data);
        impl_->last_error = std::string("写入音频流失败，静默播放: ") + SDL_GetError();
        return false;
    }

    // 淡入起点：交叉淡出时新流从 0 增益起播，由 tick() 逐步升到通道音量。
    const float start_gain = fade_ms > 0.0f
                                 ? Impl::fade_in_gain(state.volume, 0.0f, fade_ms)
                                 : state.volume;
    SDL_SetAudioStreamGain(stream, start_gain);
    SDL_ResumeAudioStreamDevice(stream);

    state.stream = stream;
    state.wav_data = data;
    state.wav_bytes = bytes;
    state.playing = true;
    state.paused = false;
    state.loop = loop;
    state.file_path = file_path;
    if (fade_ms > 0.0f) {
        state.fade_ms = fade_ms;
        state.fade_start_ms = SDL_GetTicks();
    }

    impl_->last_error.clear();
    return true;
}

bool AudioBus::play_bgm_crossfade(const std::string& resource_path, bool loop, float fade_ms) {
    // BGM 语义入口：默认走 "bgm" 通道（与 StoryRunner 的 bgm 约定一致）。
    return play_crossfade("bgm", resource_path, loop, fade_ms);
}

void AudioBus::stop(const std::string& channel) {
    Channel* state = impl_->find(channel);
    if (state) {
        impl_->clear_channel(*state);
    }
}

void AudioBus::pause(const std::string& channel) {
    Channel* state = impl_->find(channel);
    if (!state || !state->playing || !state->stream) {
        return;
    }
    // SDL3 的 SDL_PauseAudioStreamDevice 作用于整台设备，会误停其它 channel；
    // 这里用增益 0 实现"本通道暂停"，保证 bgm / sfx / voice 互不影响。
    SDL_SetAudioStreamGain(state->stream, 0.0f);
    state->paused = true;
}

void AudioBus::set_bgm_crossfade_ms(float ms) {
    // 负数/NaN 归一到 0（硬切）；consume() 的剧情切曲按此时长交叉淡出。
    impl_->bgm_crossfade_ms = (std::isnan(ms) || ms < 0.0f) ? 0.0f : ms;
}

float AudioBus::bgm_crossfade_ms() const {
    return impl_->bgm_crossfade_ms;
}

void AudioBus::set_volume(const std::string& channel, float volume01) {
    Channel& state = impl_->ensure(channel);
    state.volume = clamp01(volume01);
    if (state.stream && !state.paused) {
        if (state.fade_ms > 0.0f) {
            // 正在淡入：只更新目标音量，实际增益由 tick() 按曲线逐步推进，避免跳变。
            return;
        }
        SDL_SetAudioStreamGain(state.stream, state.volume);
    }
}

void AudioBus::consume(const std::vector<AudioCommand>& commands, const ResourceManager& resources) {
    for (const AudioCommand& command : commands) {
        switch (command.op) {
        case AudioCommand::Op::Play: {
            const std::string path = resources.resolve(command.resource_id);
            if (path.empty()) {
                impl_->last_error = "未注册音频资源，静默播放: " + command.resource_id;
                SDL_Log("%s", impl_->last_error.c_str());
                break;
            }
            // 约定：bgm 通道携带循环意图；sdl3 无 stream loop API，仅记录状态。
            const bool loop = (command.channel == "bgm");
            if (loop) {
                // 剧情切 BGM 走交叉淡出（时长由 set_bgm_crossfade_ms 设置，默认 1500ms），消除硬切。
                play_bgm_crossfade(path, loop, impl_->bgm_crossfade_ms);
            } else {
                // sfx / voice 等通道保持硬切，行为完全不变。
                play(command.channel, path, loop);
            }
            break;
        }
        case AudioCommand::Op::Stop:
            stop(command.channel);
            break;
        case AudioCommand::Op::Pause:
            pause(command.channel);
            break;
        }
    }
}

void AudioBus::tick() {
    if (!available()) {
        return;
    }

    // 设备刚就绪时按序补发挂起的交叉淡出请求（init 之前下的每一单都不会被静默丢掉）。
    // 先把队列整体搬到局部再逐条补发：若补发途中设备又判为不可用，play_crossfade 会把
    // 请求重新压回 impl_->pending_crossfades（此刻已被 swap 清空），留待下次就绪再补发，
    // 既不丢曲也不会因原地重入队而死循环。
    if (!impl_->pending_crossfades.empty()) {
        std::deque<PendingCrossfade> pending;
        pending.swap(impl_->pending_crossfades);
        while (!pending.empty()) {
            PendingCrossfade req = std::move(pending.front());
            pending.pop_front();
            play_crossfade("bgm", req.path, req.loop, req.fade_ms);
        }
    }

    const Uint32 now = SDL_GetTicks();

    // 1) 正在淡入的通道：按 crossfade_gain 曲线逐步抬升实际增益到通道音量。
    for (auto& entry : impl_->channels) {
        Channel& state = entry.second;
        if (!state.stream || state.fade_ms <= 0.0f) {
            continue;
        }
        const float elapsed = static_cast<float>(now - state.fade_start_ms);
        const float gain = Impl::fade_in_gain(state.volume, elapsed, state.fade_ms);
        SDL_SetAudioStreamGain(state.stream, state.paused ? 0.0f : gain);
        if (elapsed >= state.fade_ms) {
            state.fade_ms = 0.0f; // 淡入完成，交还 set_volume 直接控制增益
            if (!state.paused) {
                SDL_SetAudioStreamGain(state.stream, state.volume);
            }
        }
    }

    // 2) 正在淡出的旧流：从各自起点平滑落到 0，到点后回收 stream 与解码缓冲。
    for (size_t i = 0; i < impl_->fade_outs.size();) {
        FadeOut& out = impl_->fade_outs[i];
        if (!out.stream) {
            impl_->finish_fadeout(i);
            impl_->fade_outs.erase(impl_->fade_outs.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        const float elapsed = static_cast<float>(now - out.start_ms);
        const float gain = Impl::fade_out_gain(out.gain_start, elapsed, out.fade_ms);
        SDL_SetAudioStreamGain(out.stream, gain);
        if (elapsed >= out.fade_ms || gain <= 0.0f) {
            impl_->finish_fadeout(i);
            impl_->fade_outs.erase(impl_->fade_outs.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }

    for (auto& entry : impl_->channels) {
        Channel& state = entry.second;
        // 只有 MP3 且声明循环的通道需要续喂；WAV 仍保持原有一次性播放行为。
        if (!state.is_mp3 || !state.loop || !state.playing || !state.stream) {
            continue;
        }
        const int queued = SDL_GetAudioStreamQueued(state.stream);
        if (queued < 0) {
            continue; // 查询失败，下一帧再试
        }
        const size_t total_bytes = state.mp3_pcm.size() * sizeof(drmp3_int16);
        if (total_bytes == 0) {
            continue;
        }
        // 留出约 0.25 秒（44100Hz stereo s16）的余量再续喂，避免循环处出现空档；
        // 极短的音频则取总长的一半作为阈值。
        const int threshold = static_cast<int>(std::min<size_t>(total_bytes / 2, 44100));
        if (queued > threshold) {
            continue;
        }
        if (!SDL_PutAudioStreamData(state.stream, state.mp3_pcm.data(), static_cast<int>(total_bytes))) {
            impl_->last_error = std::string("MP3 循环续喂失败，静默播放: ") + SDL_GetError();
            state.playing = false;
        }
    }
}

bool AudioBus::available() const {
    return impl_->subsystem_ready && impl_->device != 0;
}

std::string AudioBus::last_error() const {
    return impl_->last_error;
}

} // namespace gal::game
