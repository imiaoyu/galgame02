#pragma once

// ---------------------------------------------------------------------------
// 独立播放器：把工程导出成「双击即可玩」的可执行包。
//
// 与编辑器的关系：只共享运行时（StoryRunner / RuntimeStage / AudioBus / SaveSystem /
// GameSettings / 存档网格 / 窗口宿主），不链接任何编辑器面板。因此包体小、
// 启动快，也不会因为编辑器里的调试面板泄露剧情结构。
//
// 快捷键：空格/回车/点击 推进 · Ctrl 按住 跳过已读 · Tab 存档 · H 回看 · F1 设置 · Esc 退出
// ---------------------------------------------------------------------------

#include "gal/ui_imgui/theme_manager.h"
#include "gal/game/audio_bus.h"
#include "gal/game/game_settings.h"
#include "gal/game/read_marks.h"
#include "gal/game/gallery_store.h"
#include "gal/game/gallery_page.h"
#include "gal/game/record_page.h"
#include "gal/game/resource_manager.h"
#include "gal/game/runtime_stage.h"
#include "gal/game/save_overlay.h"
#include "gal/game/save_system.h"
#include "gal/game/snow_particle.h"
#include "gal/game/story_runner.h"
#include "gal/game/texture_manager.h"
#include "gal/game/title_screen.h"
#include "gal/ir/ir_document.h"
#include "gal/ui/theme.h"
#include "gal/ui_imgui/sdl_imgui_host.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

union SDL_Event;

namespace gal::player {

class PlayerApp {
public:
    PlayerApp() = default;
    ~PlayerApp();

    PlayerApp(const PlayerApp&) = delete;
    PlayerApp& operator=(const PlayerApp&) = delete;

    // project_path 为 project.gal.json；文件缺失时退回内置示例工程，
    // 这样即使导出时忘了带工程文件，玩家看到的也是可玩内容而不是黑屏。
    bool initialize(const std::string& project_path);
    void run();
    void shutdown();

    // ---- 验证/截图用跳转入口（配合 gal_player.exe 的 --scene / --goto / --no-title）----
    // 跳到指定场景 id：初始化 runner（若尚未开局）、把 scene_id_ 指向该场景，
    // 落到其入口节点并跑到第一个"停"的稳定态。场景不存在时返回 false（已 notify）。
    // 复用 restore() 的确定性重放路径，与读档走同一套状态复位，不引入第二套逻辑。
    bool jump_to_scene(const std::string& scene_id);
    // 跳到当前场景的指定节点（用于验证转场/滤镜/雪在特定节点的效果）。
    bool goto_node(const std::string& node_id);
    // 跳过标题门直接进游戏（等价于点「开始新游戏」）；已开局则无操作。
    void start_without_title();
    // 请求自动截图：演出时钟推进到 warmup_sec（默认 0=首个渲染帧）后，把 GL framebuffer
    // 存成 PNG，然后退出主循环。用途：沙箱/CI 无法注入鼠标点「开始新游戏」时，靠命令行
    // --screenshot 拿到进游戏后的真机画面（含雪/雨/滤镜），实现自动化视觉冒烟。
    // warmup_sec>0 可抓「雪/雨铺开后」的画面（首帧大部分粒子尚未出生，雪很少看不出观感）。
    // path 为输出 PNG 路径。
    void request_screenshot(const std::string& png_path, float warmup_sec = 0.0f);

private:
    // 由 SdlImguiHost 的 post_render_hook 在「帧已画到 back buffer、swap 之前」调用：
    // 读 GL framebuffer（下→上存储，需翻转行序）→ 编码 PNG 落盘。成功后置 screenshot_done_。
    void capture_frame_png();
    void handle_event(const SDL_Event& event, bool* running);
    void update(float dt);
    void draw();
    void draw_stage();
    // 把确定性下雪粒子画到前台 DrawList（盖在舞台与 UI 之上）。
    // 仅当 snow_enabled_ 为真时由 draw_stage 调用；关掉时完全不进这条路径。
    void draw_snow();
    // 把确定性下雨粒子（拉长雨丝）画到前台 DrawList（盖在舞台与 UI 之上）。
    // 仅当 rain_enabled_ 为真时由 draw_stage 调用；关掉时完全不进这条路径。
    void draw_rain();
    void draw_title();
    void draw_end_card();
    void draw_save_overlay();
    void draw_settings_overlay();
    void draw_backlog_overlay();
    void draw_record_overlay();
    void draw_gallery_overlay();

    // 全屏页底栏（SAVE/LOAD/CONFIG/RECORD/TITLE/QUIT）的统一路由：
    // 三个页面各自只画自己的项，跳转集中在这里，避免每页复制一份 switch。
    // 底栏点击先记下来，等本帧所有页面画完再切换：否则同一帧会同时存在
    // 两个全屏页（旧页的内容会从新页底色下透出来，且有两组可点区域）。
    void handle_page_menu(game::PageMenu action);
    void apply_page_menu(game::PageMenu action);
    void close_overlays();
    // 记录页数据：工程里的场景 + 已到访集合（来自已读标记文件）。
    std::vector<game::RecordRow> record_rows(int* completion_percent) const;

    void new_game();
    void advance_once();
    void save_slot(int slot);
    bool load_slot(int slot); // 失败时 notify 并返回 false，调用方可留在当前界面

    // 标题画面 ↔ 游戏内互转。back_to_title 落盘一次读档进度与设置，
    // 否则"玩到一半回标题再退出"会丢掉本次的已读标记。
    void refresh_continue();
    void back_to_title();

    // 顶栏提示：显示 splash_duration 秒后自动消失，不长期挂在画面上。
    void notify(const std::string& message);

    void load_settings();
    void apply_settings();
    void persist_settings();
    void load_read_marks();
    void persist_read_marks();

    gal::ui_imgui::SdlImguiHost host_;
    ui::Theme theme_;
    gal::ui_imgui::ThemeManager theme_manager_;

    ir::Project project_;
    std::unique_ptr<game::StoryRunner> runner_;
    game::RuntimeStage stage_;
    game::ResourceManager resources_;
    game::TextureManager textures_;
    game::AudioBus audio_;
    game::SaveSystem saves_;
    game::GameSettings settings_;

    game::ReadMarkStore read_marks_;
    game::GalleryStore gallery_;
    std::uint64_t marked_serial_ = 0;

    // 上次自动存档时的节点：节点一变就覆盖槽位 0。空串表示还没存过。
    std::string last_auto_node_;
    game::SaveSortMode save_sort_ = game::SaveSortMode::BySlot;

    bool save_overlay_ = false;
    bool settings_overlay_ = false;
    bool backlog_overlay_ = false;
    bool record_overlay_ = false;
    bool gallery_overlay_ = false;
    game::GalleryTab gallery_tab_ = game::GalleryTab::Cg;
    game::PageMenu pending_page_ = game::PageMenu::None;
    bool skip_held_ = false;              // 按住 Ctrl 的临时跳过
    bool hud_skip_ = false;                // 功能栏「跳过」的常开状态
    bool settings_dirty_ = false;
    bool end_card_shown_ = false;

    // --screenshot 自动截图（验证/CI 冒烟用，不传时全为空/false，行为不变）：
    // request_screenshot() 存下目标路径，run() 里首个渲染帧的 post_render_hook 触发
    // capture_frame_png() 落盘，成功后置 screenshot_done_，run() 据此退出主循环。
    std::string screenshot_path_;
    bool screenshot_done_ = false;
    // 截图预热（秒）：capture_frame_png 只在演出时钟 snow_time_ 推进到该值后才落盘。
    // 默认 0 = 抓首个渲染帧（保持原行为）。设 >0 可抓「雪/雨铺开后」的画面——首帧
    // snow_time_≈0 大部分粒子尚未出生（start_delay 0~2s 错开），抓到的雪很少，看不出观感。
    float screenshot_warmup_ = 0.0f;

    // 确定性下雪：默认关闭（不影响现有画面）。打开后每帧按 snow_time_ 画一片雪。
    // snow_time_ 是**演出确定性时钟**：只在 update() 里、且未被覆盖层/菜单/标题冻结时
    // 按 dt 累加（暂停即停），并在 new_game/load_slot 时复位为 0——因此它是「本局
    // 演出已播放时长」的确定函数，与帧率/掉帧无关，读档后从 0 重新确定性推进。
    bool snow_enabled_ = false;
    float snow_time_ = 0.0f;

    // 确定性下雨：默认关闭（不影响现有画面）。打开后每帧按 rain_time_ 画雨丝。
    // rain_time_ 与 snow_time_ 同源（演出确定性时钟，暂停即停、读档复位）。
    bool rain_enabled_ = false;
    float rain_time_ = 0.0f;

    // 验证用全屏滤镜门控：默认关闭（filter_ 保持舞台默认的极轻微暗角），
    // 设环境变量 GAL_FILTER=1 时才构造一份「暗角 + 暖色偏 + 背景模糊」的
    // ScreenFilterSettings 注入舞台，用于在真机游戏画面上确认滤镜生效。
    // 不设该环境变量时这段完全不执行，默认行为不变。
    bool filter_enabled_ = false;
    // 验证用冻结门控标记：GAL_FREEZE=1 时把舞台停在第一句，两张对照截图同一场景。
    bool frozen_once_ = false;

    // 启动先进标题画面（商业 galgame 的基本盘），选「开始/继续」才进入游戏。
    bool title_screen_ = true;
    bool game_menu_open_ = false;          // 游戏内 Esc 菜单
    int continue_slot_ = -1;               // 最近一次存档的槽号；-1 = 无档
    std::string continue_hint_;            // 标题「继续游戏」右侧的时间说明

    float last_frame_time_ = 0.0f;
    float splash_timer_ = 0.0f;
    std::string splash_message_; // 启动/存读档提示，定时清空
};

} // namespace gal::player
