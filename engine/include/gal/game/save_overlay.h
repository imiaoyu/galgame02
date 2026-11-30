#pragma once

// ---------------------------------------------------------------------------
// 存档槽位网格（共享 UI 组件）。
//
// 编辑器（游戏模式）与独立播放器都需要「16 槽位 + 背景缩略图 + 存/读/删」，
// 两处各写一份必然漂移（改一处忘另一处）。这里只负责画，动作通过回调上抛，
// 因为存/读需要用到各自的 StoryRunner，而 UI 不该知道那是什么。
//
// 文案 / 动作 / 列数来自 gal::ui::UiLayout 的 save 屏幕；几何按参考图
// （1268×714 实测）换算成相对比例，换分辨率整体缩放。配色全部从 Theme 派生。
// layout 传 nullptr 时用内置默认布局。
//
// 依赖 ImGui，故不进入 gal_core（与 runtime_stage 同级的「表现层」）。
// ---------------------------------------------------------------------------

#include "gal/game/game_page.h"
#include "gal/game/save_system.h"

#include <functional>
#include <string>

namespace gal::ui {
struct Theme;
struct UiLayout;
} // namespace gal::ui

namespace gal::game {

class ResourceManager;
class TextureManager;

struct SaveGridCallbacks {
    std::function<void(int)> on_save;   // 存档到槽位（需要 runner 状态，由调用方实现）
    std::function<void(int)> on_load;   // 从槽位读档
    std::function<void(int)> on_delete; // 删除槽位；留空时组件自行调用 SaveSystem::remove
    // 底部 BACK 按钮的额外通知（可选）。没有它时 BACK 也会关闭窗口，
    // 它只是让宿主能在关闭时做清理/记日志；不存在"必须实现"的新回调。
    std::function<void()> on_close;
};

// ---------------------------------------------------------------------------
// 分页状态（给宿主/测试用，不是必须调用）。
//
// 存档页是全屏单页布局，每页 columns × 2 个槽位。当前页保存在 save_overlay.cpp
// 的文件级变量里（单线程 UI，一个进程同时只会开一个存档页），避免用函数内
// static 在播放器/编辑器两个窗口实例之间串页。
//
// set_save_page 允许越界写入，draw_save_grid 每帧会按实际 slot_count 夹回
// [0, save_page_count()-1]；save_page() 返回最近一次绘制后的有效页（从 0 计）。
// save_page_count() 返回最近一帧算出的总页数（至少 1）。
// ---------------------------------------------------------------------------
void set_save_load_mode(bool load_mode); // 打开页面前决定 SAVE/LOAD 哪个高亮
void set_save_page(int page);
int save_page();
int save_page_count();

// 画一页槽位卡（columns × 2，参考图固定 5×2），并在页头右侧画页码控件。
// 自动存档不塞进卡片网格：它压缩在底部状态栏左侧（永远可见，不会被裁掉）。
// 槽位为空时仍可点击「保存」——这正是"往空槽写档"的正常路径。
// sort_mode 为 nullptr 时固定按槽号排列。
// current_project 非空时按工程过滤列表：跨工程槽位（含自动档）一律不显示，
// 与 load_runner_from_slot 的读档归属校验同一口径，作者同时开两个工程不再串台。
void draw_save_grid(SaveSystem& saves, ResourceManager& resources, TextureManager& textures,
                    const SaveGridCallbacks& callbacks, int slot_count,
                    SaveSortMode* sort_mode, const gal::ui::Theme& theme,
                    const gal::ui::UiLayout* layout = nullptr,
                    const std::string& current_project = {});

// "YYYY-MM-DD HH:MM:SS" -> "MM-DD HH:MM"：声明在 save_system.h（纯函数，可单测），
// 槽位格子与标题画面的"继续"提示共用。

// 存档页的统一外框：铺满整个视口的全屏页面（不再居中浮动）。
// 背景、大标题、页头留白都在这里画；Begin/End 成对，返回 false 时内部已 End。
// 内部已经画好全屏底色与标题带，调用方只需接着画网格。
// 返回 false 表示窗口未能开始（视口尺寸异常），调用方直接 return 即可。
bool begin_save_window(bool* visible, const char* title, const gal::ui::Theme& theme,
                       const gal::ui::UiLayout* layout = nullptr);

// 收尾：底部状态栏右侧（排序/提示/?）+ 7 格白色菜单条（SAVE/LOAD/CONFIG/…/BACK）。
// 没有对应回调的菜单项按 45% 亮度画成禁用态，不响应点击。
// 文案取 save 屏幕里的 close / sort_by_slot / sort_by_recent 条目。
// menu 非空时 CONFIG/RECORD/TITLE/QUIT 变为可点，点击即回调（由宿主路由到
// 对应页面）；为空时保持 45% 禁用观感——底栏不该假装这些按钮能用。
void end_save_window(bool* visible, const char* hint, SaveSortMode* sort_mode,
                     const gal::ui::Theme& theme, const gal::ui::UiLayout* layout = nullptr,
                     const PageMenuHandler& menu = nullptr);

} // namespace gal::game
