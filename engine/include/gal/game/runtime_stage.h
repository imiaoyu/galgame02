#pragma once

// ---------------------------------------------------------------------------
// 运行时舞台渲染器：把 StoryRunner 的 StageState 画成真实演出。
//
//   - 用 ImGui DrawList 绘制，与编辑器画布同栈，不引入 Skia 构建负担
//   - 背景 / 立绘用「资源 id -> 占位渐变色块」渲染，接口预留真实纹理：
//     上层通过 set_resource_tint(id, ImU32) 注入真实色，未注入时用 id 哈希生成稳定配色
//   - 不反向驱动执行器：只读 StageState，点击 / 自动播放只返回「请求」给上层消费
//
// 坐标约定：handle_click 的 local_point 是相对当前 ImGui 窗口左上角的局部坐标，
//           即 ImGui::GetIO().MousePos - ImGui::GetWindowPos()。
//           draw() 内部用窗口局部坐标做命中布局，绘制时再换算成屏幕坐标。
// ---------------------------------------------------------------------------

#include "gal/game/story_runner.h"
#include "gal/ui/screen_filter.h"
#include "gal/ui/theme.h"
#include "gal/ui/transition.h"
#include "gal/ui/ui_layout.h"

#include <functional>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "imgui.h"

namespace gal::game {

// 真实纹理查询结果：由上层（TextureManager + ResourceManager）提供，
// RuntimeStage 不依赖具体解码库，只拿到 OpenGL 纹理 id 与原始尺寸。
struct StageTexture {
    unsigned int gl_texture = 0;
    int width = 0;
    int height = 0;
    bool valid() const { return gl_texture != 0; }
};

// 纹理查询回调：resource_id -> 纹理；返回 invalid 时回退到占位色块。
using TextureLookup = std::function<StageTexture(const std::string&)>;

// 游戏内功能栏的动作。RuntimeStage 只负责"画出来 + 报告点了哪个"，
// 具体打开存档/回看/设置由上层决定——保持渲染层不依赖编辑器的面板体系。
// 顺序必须与 gal::ui::hud_button_label 严格一致（12 项）。
enum class HudAction {
    QuickSave,
    QuickLoad,
    Save,
    Load,
    Back,
    Auto,
    Skip,
    Title,
    Quit,
    Settings,
    Record,
    Hide,
    Backlog = Record, // 兼容旧调用点（旧「回看」即现在的「记录」）
};
using HudActionHandler = std::function<void(HudAction)>;

// 右侧竖排快捷列（关闭 / 语音 / 记录 / 锁定）。
enum class RailAction { Close, Voice, Record, Lock };
using RailActionHandler = std::function<void(RailAction)>;

class RuntimeStage {
public:
    // 释放转场占用的 GL 纹理（背景切换混合用）。需要 GL 上下文仍有效，与其它 GL
    // 资源持有者（TextureManager）同一释放时机。
    ~RuntimeStage();

    // 传入当前执行器状态（可为 nullptr）。只保存指针，不复制。
    void set_state(const StageState* state);
    void set_theme(const gal::ui::Theme* theme);
    // 注入作者可编辑的界面布局；传 nullptr 恢复内置默认布局。
    // 只保存指针不复制：布局由编辑器/工程持有并可能实时改动。
    void set_ui_layout(const gal::ui::UiLayout* layout);

    // 每帧绘制到当前 ImGui 窗口的可用区域（16:9 居中，最小高度 240）。
    void draw();

    // 逐字机：由上层每帧调用 update(dt_seconds) 推进。
    void update(float dt_seconds);

    // 返回 true 表示消费了点击：上层据此调用 runner.advance() / runner.choose(index)。
    // 点击选项 -> selected_choice_index() 返回选项下标；
    // 打字中点击对话框 -> 立即显示全文（消费点击但不推进）；
    // 打字完成且 waiting_for_advance 时点击对话框 -> 返回 true 请求 advance。
    bool handle_click(ImVec2 local_point);

    // 状态查询
    bool typewriter_done() const;
    int selected_choice_index() const; // -1=未选，-2=auto 模式请求 advance，>=0=选项下标

    // 本次 draw() 实际渲染的舞台矩形（屏幕像素坐标）。
    // 这是唯一权威来源：背景/立绘/对白都按它取景，调用方（如 draw_snow）直接复用，
    // **不要**再按 io.DisplaySize 自算 16:9 居中矩形——非 16:9 窗口 / 窗口有 chrome /
    // 极小窗触发 kMinStageHeight clamp 时两者会得出不同矩形，导致雪与画面错位。
    // 返回 false 表示本帧尚未算出布局（avail<=0 或还没 draw 过），调用方应跳过绘制。
    bool stage_rect(ImVec2* stage_min, ImVec2* stage_max) const;

    // 真实资源接入点：默认空，注入后 draw 用给定颜色而非哈希色。
    void set_resource_tint(const std::string& resource_id, ImU32 tint);

    // 真实纹理接入点：注入回调后，背景/立绘优先用真实贴图，
    // 查不到时自动回退到占位色块（保持静默降级）。
    void set_texture_lookup(TextureLookup lookup);

    // 说话人着色接入点：按对白 speaker（显示名）返回角色色 IM_COL32。
    // 返回 0 表示"该说话人没有配置颜色"，姓名回退到主题/元素样式色。
    // 上层（编辑器 / 播放器）注入 find_character_by_name(project, speaker)->color 的解析；
    // RuntimeStage 不持有 Project，故走回调而非直接查表。
    using SpeakerColorLookup = std::function<ImU32(const std::string& speaker)>;
    void set_speaker_color_lookup(SpeakerColorLookup lookup) {
        speaker_color_lookup_ = std::move(lookup);
    }

    // 配置
    // 功能栏：注入回调后点击按钮会回调；未注入时按钮只画不可点（预览面板用）。
    void set_hud_action_handler(HudActionHandler handler);
    // 右侧竖排快捷列：与功能栏同一套契约（未注入时只画不可点）。
    void set_rail_action_handler(RailActionHandler handler);
    // 锁定：锁定后鼠标点击不再推进对白（功能栏/右列按钮仍可点，键盘推进由宿主控制）。
    void set_locked(bool locked) { locked_ = locked; }
    bool locked() const { return locked_; }
    // 自动/跳过的激活态由上层同步进来（状态单一真相源在 host）。
    void set_skip_active(bool active) { skip_active_ = active; }
    bool skip_active() const { return skip_active_; }
    // 功能栏 / 右列点击命中：命中则回调并返回 true。上层应先于 handle_click 调用，
    // 避免点按钮顺带推进一句对白。两处命中都在这一个入口消费。
    bool click_hud(ImVec2 local_point);
    bool hud_hidden() const { return hud_hidden_; }
    void set_hud_hidden(bool hidden) { hud_hidden_ = hidden; }

    void set_chars_per_second(float cps); // 默认 40，打字速度
    void set_auto_mode(bool enabled);      // 自动播放：打完后停留 auto_delay 自动 advance
    bool auto_mode() const { return auto_mode_; }
    void set_auto_delay(float seconds);    // 默认 1.2

    // ---- 全屏滤镜（见 gal/ui/screen_filter.h）。----
    // 确定性：参数由宿主一次性注入，draw 每帧只读、不含随机/跨帧累积。
    // 默认 = 极轻微暗角 + 其余关闭，不改变现有观感。改参数即置脏，背景模糊/景深
    // 下一帧按新参数重算（背景纹理按 id + 参数缓存，静态背景下稳态零重算）。
    void set_filter_settings(const gal::ui::ScreenFilterSettings& s) {
        filter_ = s;
        filter_dirty_ = true;
    }
    const gal::ui::ScreenFilterSettings& filter_settings() const { return filter_; }

    // ---- 选项键盘导航（由上层 SDL 事件里调用；内部只记录高亮，不消费事件）----
    // 相对移动当前高亮选项；delta>0 向下、<0 向上，循环回绕。无选项时为空操作。
    void move_choice_selection(int delta);
    // 确认当前高亮选项：把它写入 selected_choice_（供上层 choose）并返回下标；
    // 无选项时返回 -1 且不改变 selected_choice_。
    int confirm_choice();

private:
    struct HitRect {
        ImVec2 min;
        ImVec2 max;
        bool contains(ImVec2 p) const {
            return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y;
        }
    };

    // 场景转场：切背景时把「上一帧显示的画面」按转场类型过渡到新背景（溶解/淡入淡出/
    // 擦除/闪白/震动，见 gal/ui/transition.h）。转场帧是 (起始画面, 目标背景, t) 的解析函数，
    // t 由演出确定性时钟驱动（update 的 dt 累加：暂停即停、同状态同 t 可复现）。
    // 成本只在转场进行中的那几百毫秒发生：起始帧 / 目标背景各回读一次 GL 纹理到
    // 工作分辨率，之后每帧 CPU 混合 + 更新一张 GL 纹理铺满舞台；背景无变化时零开销。
    struct SceneTransition {
        bool active = false;
        gal::ui::TransitionType type = gal::ui::TransitionType::Dissolve;
        float elapsed = 0.0f;             // 已进行时长（演出确定性时钟，秒）
        float duration = 0.8f;            // 总时长（秒）
        int work_w = 0;                   // 混合工作分辨率（<= 舞台尺寸，控制 CPU 成本）
        int work_h = 0;
        std::vector<uint8_t> from_rgba;   // 起始画面（work_* RGBA8）
        std::vector<uint8_t> to_rgba;     // 目标背景（work_* RGBA8，转场期间不变）
        std::vector<uint8_t> blend_rgba;  // 本帧混合结果（work_* RGBA8）
        unsigned int work_texture = 0;    // 混合结果上传的 GL 纹理（转场期间每帧更新）
        int work_tex_w = 0;               // work_texture 当前分配的尺寸（尺寸变了才重建）
        int work_tex_h = 0;
        unsigned int display_texture = 0; // 上一帧实际显示的混合结果（供转场中再次切背景续接）
        int display_w = 0;                // display_texture 的尺寸
        int display_h = 0;
    };
    SceneTransition transition_;
    // 上一帧画出的背景资源 id：与本帧不同即触发一次转场。
    std::string last_drawn_background_;

    // -----------------------------------------------------------------------
    // 背景模糊 / 景深（路线乙）：对背景纹理做 CPU 卷积后上传工作纹理。
    // 复用场景转场的回读/上传设施（read_texture_downsampled / upload_rgba_texture）。
    // galgame 背景是静态的：按 (背景 id + 滤镜参数) 缓存一次卷积结果，稳态每帧只
    // AddImage 缓存纹理（零重算、零回读）。背景切换或参数变化才重算一次。
    // 默认关闭；打开后背景会从占位渐变切换为「真实贴图的模糊/景深版」（opt-in）。
    // -----------------------------------------------------------------------
    struct BackgroundFilter {
        bool active = false;
        std::string source_bg;            // 已处理的背景 id（缓存命中判断）
        int work_w = 0, work_h = 0;       // 处理工作分辨率
        unsigned int work_texture = 0;    // 卷积结果上传的 GL 纹理
        int work_tex_w = 0, work_tex_h = 0;
        int  last_radius = -1;            // 上次处理用的参数（变化即重算）
        float last_sigma = -1.0f;
        bool last_dof = false;
        float last_focus = -1.0f;
    };
    BackgroundFilter bg_filter_;
    void release_background_filter();

    // 全屏滤镜参数（宿主注入，draw 只读）+ 脏标记（参数变化触发背景滤镜重算）。
    gal::ui::ScreenFilterSettings filter_;
    bool filter_dirty_ = true;
    // 推进转场计时（update 调用）；到时结束并释放混合资源。
    void update_transition(float dt_seconds);
    // 释放工作纹理与混合缓冲（转场结束/背景无变化时；display_texture 保留供续接）。
    void reset_transition();
    // 释放 display_texture（仅析构时调用：转场结束后它仍持有最后一帧画面供续接）。
    void release_display_texture();

    // 新台词 / 新选项组时重置逐字机、自动计时与选择结果。
    void sync_state();
    // 返回 nullptr 表示未注入，走哈希配色。
    const ImU32* find_tint(const std::string& id) const;

    // 每 slot 立绘视觉状态机：淡入 / 差分 crossfade / 淡出隐藏。
    struct SpriteVisual {
        std::string current_resource;   // 当前目标资源 id
        std::string prev_resource;      // 差分过渡时的旧资源 id
        float alpha = 0.0f;             // current 的透明度 0..1
        float prev_alpha = 0.0f;        // prev 的透明度（crossfade 用）
        float fade_duration = 0.6f;     // 当前过渡时长（秒）
        bool transitioning = false;     // 是否正在过渡
        float target_alpha = 1.0f;      // alpha 的推进目标：1=显示，0=淡出隐藏
        bool remove_when_done = false;  // 淡出完成后从 map 移除该 slot
    };
    // 对比 state_->sprites 与 sprite_visuals_，同步淡入 / 差分 / 隐藏。
    void sync_sprites();
    // 推进所有 slot 的 alpha / prev_alpha（由 update 调用）。
    void advance_sprite_visuals(float dt_seconds);

    const StageState* state_ = nullptr;
    const gal::ui::Theme* theme_ = nullptr;
    const gal::ui::UiLayout* ui_layout_ = nullptr; // nullptr = 使用内置默认布局
    std::unordered_map<std::string, ImU32> tints_;
    TextureLookup texture_lookup_;
    SpeakerColorLookup speaker_color_lookup_; // 说话人角色色（可空，空则姓名走主题色）

    float chars_per_second_ = 40.0f;
    bool auto_mode_ = false;
    bool skip_active_ = false;
    // 「隐藏」按钮：连对话框与功能栏一起藏起来，只留画面；任意点击恢复。
    bool hud_hidden_ = false;
    HudActionHandler hud_handler_;
    // 命中项自带动作：不再依赖"下标与动作表隐式对齐"，
    // 将来按最小宽度跳过个别按钮时也不会点错。
    struct HudHit {
        HitRect rect;
        HudAction action;
    };
    std::vector<HudHit> hud_hits_;
    RailActionHandler rail_handler_;
    // 右列命中项：与 hud_hits_ 同样的「矩形自带动作」，不依赖下标推断。
    struct RailHit {
        HitRect rect;
        RailAction action;
    };
    std::vector<RailHit> rail_hits_;
    bool locked_ = false;
    float auto_delay_ = 1.2f;

    // 逐字机（浮点累计，绘制时向下取整为已显示字符数）
    float revealed_chars_ = 0.0f;
    float auto_timer_ = 0.0f;
    bool auto_requested_ = false; // 本次台词已发出 advance 请求，避免重复触发
    std::string last_line_key_;   // speaker + text，变化即视为新台词
    std::string last_choices_key_;// 选项文本拼接，变化即视为新选项组
    int selected_choice_ = -1;

    // 立绘视觉状态：slot -> 状态机，驱动淡入淡出与表情差分 crossfade。
    std::map<std::string, SpriteVisual> sprite_visuals_;

    // 选项键盘导航与出现动画。
    int keyboard_selected_ = 0;             // 键盘当前高亮选项下标
    double choices_appear_time_ = 0.0;      // 选项组首次出现时间（ImGui::GetTime）
    float choice_progress_ = 1.0f;          // 选项组淡入进度 0..1（draw 重算，绘制/命中共用）
    double choice_hint_until_ = 0.0;        // 用过上下键后，操作提示显示到此刻（2 秒）
    std::string last_choices_appear_key_;   // 检测新选项组，重置出现动画

    // draw() 缓存的窗口局部坐标布局，供 handle_click 命中测试。
    // 注意：stage_min_/stage_max_ 是**窗口局部**坐标，屏幕坐标 = 局部 + GetWindowPos()，
    // stage_rect() 负责这一步换算并对外暴露屏幕矩形。
    bool has_layout_ = false;
    ImVec2 stage_min_ = ImVec2(0.0f, 0.0f);
    ImVec2 stage_max_ = ImVec2(0.0f, 0.0f);
    ImVec2 dialog_min_ = ImVec2(0.0f, 0.0f);
    ImVec2 dialog_max_ = ImVec2(0.0f, 0.0f);
    std::vector<HitRect> choice_hits_;
};

} // namespace gal::game
