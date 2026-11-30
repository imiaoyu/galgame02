#pragma once

// ---------------------------------------------------------------------------
// 运行时 HUD 组件（编辑器游戏模式与独立播放器共用）。
//
// 两端的设置面板、回看列表此前各写了一份，改一处忘另一处只是时间问题。
// 这里只画控件，不做窗口管理、不碰持久化——那些是各自 App 的职责。
//
// 窗口几何/标题来自 UiScreen + 对应 panel 元素，控件文案/区间/动作来自
// screen.items，视觉统一走 ui_kit。传 nullptr screen 的旧重载保留以兼容调用点。
// ---------------------------------------------------------------------------

#include "gal/game/game_page.h"
#include "gal/ui/ui_layout.h"

#include <cstdint>
#include <functional>
#include <vector>

namespace gal::game {

struct GameSettings;
struct BacklogEntry;
class RuntimeStage;
class AudioBus;
class StoryRunner;
class ReadMarkStore;

// 按 action 在 screen.items 里查条目；找不到时回退默认屏幕的同名 action，
// 再找不到返回静态空项（label 为空）。返回引用稳定。
const gal::ui::UiScreenItem& screen_item(const gal::ui::UiScreen& screen,
                                         gal::ui::UiAction action);

// 画设置控件（音量 / 文字速度 / 自动播放 / 跳过策略），按 screen.items 顺序绘制，
// 不含窗口与底部按钮。screen 为 nullptr 时使用默认 settings 屏幕。
// 返回 true 表示本帧有改动；调用方负责 apply_settings() 与落盘。
bool draw_settings_widgets(GameSettings& settings, const gal::ui::UiScreen* screen);
bool draw_settings_widgets(GameSettings& settings); // 兼容旧调用点：转发 nullptr

// 画回看列表（不含窗口）。内容增长时自动跟随到底，用户上翻后不再打扰。
// screen 参数目前仅用于与设置面板保持一致的接口形态；为 nullptr 时走默认外观。
void draw_backlog_body(const std::vector<BacklogEntry>& entries,
                       const gal::ui::UiScreen* screen);
void draw_backlog_body(const std::vector<BacklogEntry>& entries); // 兼容旧调用点

// 设置 / 回看窗口的完整外壳：按 screen 数据摆窗口、画控件与底栏，
// 两端宿主只传回调与各自的提示文案，不再各写一份窗口管理。
// on_change 在任一项被修改后调用一次；on_persist 在松手后调用一次。
// 两个窗口都改成全屏页（与存档/记录同一套外壳）。menu 用于底栏跳转；
// 为空时除"当前页"与 BACK 以外的项保持禁用。
void draw_settings_window(bool* visible, GameSettings& settings, bool* dirty,
                          const gal::ui::Theme& theme, const gal::ui::UiLayout* layout,
                          const std::function<void()>& on_change,
                          const std::function<void()>& on_persist, const char* hint,
                          const PageMenuHandler& menu = nullptr);
// 回看页参考图没有底栏，因此不接 PageMenuHandler：Esc / H 关闭。
void draw_backlog_window(bool* visible, const std::vector<BacklogEntry>& entries,
                         const gal::ui::Theme& theme, const gal::ui::UiLayout* layout,
                         const char* hint);

// 把设置下发到运行时（文字速度 / 自动播放间隔 / 三通道音量）。
// 两端共用，避免以后新增设置项时只改了一边。
void apply_settings_to_runtime(const GameSettings& settings, RuntimeStage& stage, AudioBus& audio);

// 消费舞台产生的推进请求（自动播放到期 / 选项被确认）。无请求时为空操作。
void drain_stage_request(RuntimeStage& stage, StoryRunner& runner);

// 把当前台面记为「本次会话已读」；line_serial 未变时为空操作（避免每帧重复插入）。
void mark_stage_line(const StoryRunner& runner, ReadMarkStore& marks,
                     std::uint64_t* marked_serial);

// 跳过已读：连续越过「上次启动前读过」的内容，遇到未读行或选项即停。
// 内含步数上限，防止条件跳转构成死循环时卡住主线程。
void skip_read_lines(RuntimeStage& stage, StoryRunner& runner, const GameSettings& settings,
                     ReadMarkStore& marks, std::uint64_t* marked_serial);

} // namespace gal::game
