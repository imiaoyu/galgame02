#include "gal/player/player_app.h"

#include "gal/game/save_overlay.h"
#include "gal/game/game_draw.h"
#include "gal/game/game_page.h"
#include "gal/game/game_ui.h"
#include "gal/game/window_mode.h"
#include "gal/game/save_runner.h"
#include "gal/game/snow_particle.h"
#include "gal/game/rain_particle.h"
#include "gal/game/ui_kit.h"
#include "gal/util/path_util.h"      // asset_root_for_project: 按工程目录定位 assets/
#include "gal/util/color_util.h"     // theme_to_imcol32：角色色 #RRGGBB -> IM_COL32
#include "gal/ui/theme.h"            // Theme::parse_color：解析角色 color 字符串

#include "min_png.h"                 // png::write_png：--screenshot 把 GL framebuffer 存 PNG

#include "imgui.h"
#include "imgui_impl_sdl3.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_opengl.h>         // glReadPixels/glGetIntegerv：读 framebuffer 存截图

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <utility>
#include <vector>

namespace gal::player {

PlayerApp::~PlayerApp() {
    shutdown();
}

bool PlayerApp::initialize(const std::string& project_path) {
    SDL_Log("[init] enter initialize: %s", project_path.c_str());
    ui_imgui::SdlImguiHost::Config config;
    config.width = 1280;
    config.height = 720;
    config.font_size = 21.0f;
    config.docking = false; // 播放器不需要 DockSpace

    std::string error;
    if (!ir::project_load(project_path, &project_, &error)) {
        // 导出时漏带工程文件是常见失误：与其黑屏，不如载入内置示例并提示。
        project_ = ir::make_sample_project();
        notify("工程加载失败（" + error + "），已载入内置示例");
    }
    SDL_Log("[init] project loaded: %s", project_.name.c_str());
    config.title = project_.name.empty() ? "Galgame" : project_.name;

    SDL_Log("[init] creating host window");
    if (!host_.create(config)) return false;
    SDL_Log("[init] host created");

    // 示例工程用 Summer Pockets 风（浅底海蓝）预设，游戏内 UI 默认走配套的
    // 扁平对白布局；作者若要其它观感，可在工程里覆盖 token 或换内置主题。
    // 配色跟着工程记的 UI 套装走：经典套装用暗色，SP 套装用海蓝。
    // 作者在编辑器里换套装后导出，播放器不会还停在旧配色上。
    theme_ = project_.ui.preset == "classic" ? ui::Theme::builtin_dark()
                                             : ui::Theme::builtin_summerpockets();
    theme_manager_.set_theme(theme_);
    theme_manager_.apply(1.0f);

    resources_.register_project(project_);
    // ★ 资源根与编辑器同一套推导：按工程文件所在目录定位 assets/（asset_root_for_project）。
    //   此前播放器漏了这步，靠 root_dir_ 默认值 "assets/"（相对 cwd）——从非工程目录启动
    //   播放器时资源全找不到，背景/立绘退化成占位图形。现与编辑器共用同一推导，并在推导出的
    //   assets/ 不存在时（示例工程/无工程文件，回退到相对 cwd 的 assets/ 但那里没有）从 exe
    //   目录向上回溯定位真实 assets/（源码树 engine/assets/），与编辑器 sync_asset_root 同逻辑。
    std::string asset_root = gal::util::asset_root_for_project(project_path);
    if (!gal::util::file_exists_utf8(asset_root)) {
        if (const char* base = SDL_GetBasePath()) {
            const std::string walkup = gal::util::find_assets_root_walkup(base);
            if (!walkup.empty()) asset_root = walkup;
        }
    }
    resources_.set_root(asset_root);
    stage_.set_theme(&theme_);
    // 导出包里作者调好的界面跟着工程走；没有 ui 字段时投影到内置默认布局。
    stage_.set_ui_layout(&project_.ui);

    // 功能栏回调：RuntimeStage 只报告点了哪个，开关哪些窗口由这里决定。
    // 这是"菜单栏必须显式可点"的落地——玩家不必先知道 Tab/H/F1 才能存档。
    stage_.set_hud_action_handler([this](game::HudAction action) {
        switch (action) {
            case game::HudAction::QuickSave:
                if (runner_ != nullptr) save_slot(16);
                break;
            case game::HudAction::QuickLoad:
                if (runner_ != nullptr) load_slot(16);
                break;
            case game::HudAction::Save:
                close_overlays();
                game::set_save_load_mode(false);
                save_overlay_ = true;
                break;
            case game::HudAction::Load:
                close_overlays();
                game::set_save_load_mode(true);
                save_overlay_ = true;
                break;
            case game::HudAction::Back:
                // 引擎没有历史回退能力，渲染层把这一项画成禁用；这里留空以免误动作。
                break;
            case game::HudAction::Record:
                // 底栏 RECORD = 记录页（参考图）；回看仍走 H / 滚轮。
                close_overlays();
                game::set_record_scroll(0);
                record_overlay_ = true;
                break;
            case game::HudAction::Auto:
                // 自动与跳过互斥：两个都开会在同一帧各推一次，多跳一句。
                stage_.set_auto_mode(!stage_.auto_mode());
                if (stage_.auto_mode()) hud_skip_ = false;
                break;
            case game::HudAction::Skip:
                hud_skip_ = !hud_skip_;
                if (hud_skip_) stage_.set_auto_mode(false);
                break;
            case game::HudAction::Title:
                // 与 Esc 菜单的"返回标题"同一路径，复用状态复位，避免两套流程。
                back_to_title();
                break;
            case game::HudAction::Quit:
            {
                SDL_Event quit{};
                quit.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
                break;
            }
            case game::HudAction::Settings:
                close_overlays();
                settings_overlay_ = true;
                break;
            case game::HudAction::Hide:
                // 渲染层会同时停掉自动/跳过；这里只需要清掉本地的常开跳过。
                hud_skip_ = false;
                break;
        }
    });

    // 右侧竖排快捷列：关闭（隐藏界面）/ 语音（重播）/ 记录（回看）/ 锁定（阻止鼠标推进）。
    stage_.set_rail_action_handler([this](game::RailAction action) {
        switch (action) {
            case game::RailAction::Close:
                stage_.set_hud_hidden(true);
                hud_skip_ = false;
                break;
            case game::RailAction::Voice:
                // 语音重播尚未接音频通道：显式忽略，避免看起来能点却毫无反应。
                break;
            case game::RailAction::Record:
                close_overlays();
                backlog_overlay_ = true;
                break;
            case game::RailAction::Lock:
                // 锁定的语义是"别推进"：自动/跳过若还开着，锁定就形同虚设。
                stage_.set_locked(!stage_.locked());
                if (stage_.locked()) {
                    stage_.set_auto_mode(false);
                    hud_skip_ = false;
                    skip_held_ = false;
                }
                break;
        }
    });
    stage_.set_texture_lookup([this](const std::string& resource_id) -> game::StageTexture {
        const std::string path = resources_.resolve(resource_id);
        if (path.empty()) {
            // 资源 id 既不在工程资源表、也不像路径 → 无从加载。每个 id 只警告一次，避免每帧刷屏。
            if (warned_missing_.insert(resource_id).second) {
                SDL_Log("[资源缺失] id=\"%s\" 不在工程资源表且不像路径，无从加载（将显示占位图形）",
                        resource_id.c_str());
            }
            return {};
        }
        const game::TextureInfo* info = textures_.load(path);
        if (info == nullptr || !info->valid()) {
            // 路径解析成功但文件加载失败：最常见的「图片没打进 assets/」失误。打印完整路径，
            // 让作者一眼看出该把资源放哪 / 为何找不到（中文路径已走宽字符，非路径编码问题）。
            if (warned_missing_.insert(resource_id).second) {
                SDL_Log("[资源缺失] id=\"%s\" 路径=\"%s\" 加载失败（文件不存在？将显示占位图形）",
                        resource_id.c_str(), path.c_str());
            }
            return {};
        }
        return game::StageTexture{info->gl_texture, info->width, info->height};
    });

    // 说话人着色：按对白 speaker（显示名）查角色表取 color。查不到 / 未配色返回 0，
    // RuntimeStage 回退到姓名框主题色。与编辑器预览、独立播放器两端观感一致。
    stage_.set_speaker_color_lookup([this](const std::string& speaker) -> ImU32 {
        const ir::Character* ch = ir::find_character_by_name(project_, speaker);
        if (ch == nullptr || ch->color.empty()) return 0;
        bool ok = false;
        const std::uint32_t rgba = ui::Theme::parse_color(ch->color, &ok);
        if (!ok) return 0;
        return gal::util::theme_to_imcol32(rgba);
    });

    audio_.init();
    load_settings();
    // 确定性下雪默认关闭；设环境变量 GAL_SNOW=1 可打开看效果（无需改代码重编）。
    if (const char* env = std::getenv("GAL_SNOW"); env != nullptr && env[0] != '\0'
        && std::strcmp(env, "0") != 0) {
        snow_enabled_ = true;
    }
    // 确定性下雨默认关闭；设环境变量 GAL_RAIN=1 可打开看效果（无需改代码重编）。
    if (const char* env = std::getenv("GAL_RAIN"); env != nullptr && env[0] != '\0'
        && std::strcmp(env, "0") != 0) {
        rain_enabled_ = true;
    }
    // 启动即按存档里的窗口设置开窗：全屏 / 上次分辨率在重启后仍然生效。
    gal::game::apply_window_mode(host_.window(), settings_, /*recenter=*/true);
    load_read_marks();
    gallery_.load("saves/gallery.json");
    // 不再直接 new_game()：先进标题画面，「开始/继续」由玩家决定。
    // 标题需要知道最近存档的时间来渲染「继续游戏」的说明。
    refresh_continue();
    // 验证用自动开始入口：设 GAL_AUTOSTART=1 时跳过标题门、像点「开始新游戏」
    // 那样初始化 runner 直接进入第一幕。用于沙箱/自动化截图（沙箱无法注入鼠标
    // 点击标题按钮）。不设该环境变量时这段完全不执行，默认行为仍是先进标题画面。
    if (const char* env = std::getenv("GAL_AUTOSTART"); env != nullptr && env[0] != '\0'
        && std::strcmp(env, "0") != 0) {
        new_game();
    }
    // 验证用全屏滤镜门控：设 GAL_FILTER 时把一份 ScreenFilterSettings 注入舞台，
    // 用于在真机游戏画面上确认自研滤镜生效。取值：
    //   1 / full     = 暗角 + 暖色偏 + 背景模糊（完整滤镜）
    //   vignette     = 只暗角
    //   grade        = 只暖色偏
    //   blur         = 只背景模糊
    // 不设或设 0 时不注入，舞台保持默认参数，观感与之前完全一致。
    if (const char* env = std::getenv("GAL_FILTER"); env != nullptr && env[0] != '\0'
        && std::strcmp(env, "0") != 0) {
        const std::string mode = env;
        gal::ui::ScreenFilterSettings fs;
        const bool want_vignette = (mode == "1" || mode == "full" || mode == "vignette");
        const bool want_grade    = (mode == "1" || mode == "full" || mode == "grade");
        const bool want_blur     = (mode == "1" || mode == "full" || mode == "blur");
        fs.vignette_enabled = want_vignette;
        fs.vignette_strength = 0.65f;      // 四角明显压暗
        fs.vignette_inner = 0.30f;
        fs.vignette_outer = 0.90f;
        fs.grade_enabled = want_grade;
        fs.grade_r = 1.18f;                // 暖黄档（PoC 一致）
        fs.grade_g = 1.02f;
        fs.grade_b = 0.80f;
        fs.blur_enabled = want_blur;       // 背景轻微柔焦，突出前景
        fs.blur_radius = 4;
        fs.blur_sigma = 2.0f;
        stage_.set_filter_settings(fs);
    }
    return true;
}

void PlayerApp::refresh_continue() {
    continue_slot_ = -1;
    continue_hint_.clear();
    std::string error;
    // 标题画面的「继续」只认当前工程的档：跨工程槽位读档会被归属校验拦下，
    // 与其给出一个点了必失败的提示，不如从一开始就不显示（与存档列表同一口径）。
    const std::vector<game::SaveSlot> slots =
        game::filter_slots_by_project(saves_.list(&error), project_.name);
    const game::SaveSlot* latest = nullptr;
    for (const game::SaveSlot& slot : slots) {
        // saved_at 是 "YYYY-MM-DD HH:MM:SS" 定宽格式，字典序即时间序。
        if (latest == nullptr || slot.saved_at > latest->saved_at) latest = &slot;
    }
    if (latest != nullptr) {
        continue_slot_ = latest->slot;
        continue_hint_ = game::format_save_stamp(latest->saved_at);
    }
}

void PlayerApp::back_to_title() {
    if (runner_ != nullptr) {
        // 与 shutdown 同语义：离开运行态前把进度性数据落盘。
        persist_read_marks();
        persist_settings();
        gallery_.persist("saves/gallery.json");
    }
    runner_.reset();
    stage_.set_state(nullptr);
    stage_.set_auto_mode(false);
    stage_.set_hud_hidden(false);
    // 锁定是"本局"状态：回标题必须解除，否则下一局开局就点不动。
    stage_.set_locked(false);
    hud_skip_ = false;
    close_overlays();
    game_menu_open_ = false;
    end_card_shown_ = false;
    marked_serial_ = 0;
    last_auto_node_.clear();
    title_screen_ = true;
    refresh_continue();
}

void PlayerApp::new_game() {
    runner_ = std::make_unique<game::StoryRunner>(project_);
    runner_->set_gallery(&gallery_);
    if (!runner_->start()) {
        notify("启动失败：入口场景或入口节点缺失");
        stage_.set_state(nullptr);
        return;
    }
    stage_.set_state(&runner_->state());
    // 新开一局同样清掉上一局的锁定/自动/跳过，避免"开局点不动"。
    stage_.set_locked(false);
    stage_.set_auto_mode(false);
    hud_skip_ = false;
    apply_settings();
    end_card_shown_ = false;
    marked_serial_ = 0;
    // 演出确定性时钟归零：新开局从入口节点确定性重放同一片雪。
    snow_time_ = 0.0f;
    // 清空后第一帧 update 就会写一次自动存档：进游戏立刻有档次可读。
    last_auto_node_.clear();
    hud_skip_ = false;
    title_screen_ = false;
    game_menu_open_ = false;
    stage_.set_auto_mode(false);
    stage_.set_hud_hidden(false);
    close_overlays();
}

// ---------------------------------------------------------------------------
// 验证/截图用跳转入口。复用 StoryRunner::restore() 这条确定性重放路径
//（与读档完全一致：清空音频命令/回看、复位舞台状态、跑到第一个"停"），
// 不引入第二套跳转逻辑。仅在命令行显式传 --scene / --goto 时才被调用，
// 不传时完全不执行，默认行为不变。
// ---------------------------------------------------------------------------
bool PlayerApp::jump_to_scene(const std::string& scene_id) {
    if (project_.find_scene(scene_id) == nullptr) {
        notify("跳转失败：找不到场景 " + scene_id);
        return false;
    }
    // 未开局（还在标题门）时先初始化 runner；已开局则复用现有 runner。
    if (runner_ == nullptr) new_game();
    if (runner_ == nullptr) return false;
    const ir::Scene* scene = project_.find_scene(scene_id);
    std::map<std::string, std::string> vars = runner_->variables();
    if (!runner_->restore(scene_id, scene->entry_node, 0, vars)) {
        notify("跳转失败：场景入口节点缺失 " + scene_id);
        return false;
    }
    title_screen_ = false;
    return true;
}

bool PlayerApp::goto_node(const std::string& node_id) {
    if (runner_ == nullptr) new_game();
    if (runner_ == nullptr) return false;
    std::map<std::string, std::string> vars = runner_->variables();
    // restore 到目标节点、动作序号 0，跑到第一个"停"的稳定态。
    if (!runner_->restore(runner_->scene_id(), node_id, 0, vars)) {
        notify("跳转失败：找不到节点 " + node_id);
        return false;
    }
    title_screen_ = false;
    return true;
}

void PlayerApp::start_without_title() {
    if (runner_ == nullptr) new_game(); // 仅在还在标题门时开局；已开局则无操作
}

void PlayerApp::shutdown() {
    if (runner_ != nullptr) {
        persist_read_marks();
        persist_settings();
        gallery_.persist("saves/gallery.json");
    }
    runner_.reset();
    stage_.set_state(nullptr);
    audio_.stop("bgm");
    audio_.stop("sfx");
    audio_.stop("voice");
    audio_.shutdown();
    host_.destroy();
}

// ---------------------------------------------------------------------------
// 事件与推进
// ---------------------------------------------------------------------------

void PlayerApp::handle_event(const SDL_Event& event, bool* running) {
    if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
        *running = false;
        return;
    }
    // 滚轮上滑打开回看：几乎全部商业 galgame 都有这个操作，
    // 玩家不会先去记 H 键，滚一下是最自然的第一反应。
    if (event.type == SDL_EVENT_MOUSE_WHEEL && event.wheel.y > 0.0f) {
        if (!title_screen_ && !game_menu_open_ && !stage_.hud_hidden() && !save_overlay_
            && !settings_overlay_ && !record_overlay_ && !gallery_overlay_ && !end_card_shown_) {
            backlog_overlay_ = true;
        }
        return;
    }
    if (event.type != SDL_EVENT_KEY_DOWN || event.key.repeat) return;
    const SDL_Keycode key = event.key.key;

    if (key == SDLK_ESCAPE) {
        if (title_screen_) {
            // 标题画面上 Esc 只负责关设置/退出程序。
            // 画廊开着时不在这里关:交给画廊页自己处理,它要先退 CG 放大态再关页。
            if (settings_overlay_) settings_overlay_ = false;
            else if (gallery_overlay_) { /* 画廊页自处理 Esc */ }
            else *running = false;
            return;
        }
        if (stage_.hud_hidden()) {
            // 隐藏界面时 Esc 先恢复界面，其他键不响应剧情操作。
            stage_.set_hud_hidden(false);
            return;
        }
        if (game_menu_open_) {
            game_menu_open_ = false;
        } else if (save_overlay_ || settings_overlay_ || backlog_overlay_ || record_overlay_) {
            close_overlays();
        } else if (gallery_overlay_) {
            // 画廊开着时 Esc 不在这里关:交给画廊页自己处理——放大态先退回网格,
            // 再按一次 Esc 才关整页(见 gallery_page.cpp 的 Esc 分支)。
        } else {
            // Esc 不再直接退出程序：改弹游戏内菜单（继续/存读档/返回标题/退出）。
            game_menu_open_ = true;
        }
        return;
    }
    if (title_screen_) return;                 // 标题画面只认 Esc 和鼠标
    if (game_menu_open_) return;               // 菜单打开时不响应任何游戏快捷键

    if (stage_.hud_hidden()) {
        // 隐藏界面时键盘不应继续操作剧情（尤其 Enter 会选中看不见的选项）。
        return;
    }
    // 三个覆盖层互斥：同时开两个会互相遮挡，且点击语义会打架。
    if (key == SDLK_TAB) {
        const bool open = !save_overlay_;
        close_overlays();
        // 用快捷键打开存档页时固定回"保存"模式，不继承上次在页里点过 LOAD 的状态。
        game::set_save_load_mode(false);
        save_overlay_ = open;
        return;
    }
    if (key == SDLK_H) {
        const bool open = !backlog_overlay_;
        close_overlays();
        backlog_overlay_ = open;
        return;
    }
    if (key == SDLK_F1) {
        const bool open = !settings_overlay_;
        close_overlays();
        settings_overlay_ = open;
        return;
    }
    if (key == SDLK_F5) {
        save_slot(16);
        return;
    }
    if (key == SDLK_F9) {
        load_slot(16);
        return;
    }

    // 覆盖层打开时不响应推进，否则点「读取」会顺带跳过一句对白。
    if (save_overlay_ || settings_overlay_ || backlog_overlay_ || record_overlay_
        || end_card_shown_) return;
    if (runner_ == nullptr) return;

    if (!runner_->state().pending_choices.empty()) {
        if (key == SDLK_UP) {
            stage_.move_choice_selection(-1);
        } else if (key == SDLK_DOWN) {
            stage_.move_choice_selection(1);
        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
            const int index = stage_.confirm_choice();
            if (index >= 0) {
                runner_->choose(static_cast<std::size_t>(index));
                stage_.set_state(&runner_->state());
            }
        }
        return;
    }
    if (key == SDLK_SPACE || key == SDLK_RETURN) advance_once();
}

void PlayerApp::advance_once() {
    if (runner_ == nullptr) return;
    runner_->advance();
    stage_.set_state(&runner_->state());
}

void PlayerApp::update(float dt) {
    if (runner_ == nullptr) return;
    // 验证用冻结门控：设 GAL_FREEZE=1 时只把舞台推进到第一句就停住，
    // 供滤镜开/关两张截图落在同一场景上做对照（否则 Wait 会随时间自动越句，
    // 两次启动抓到的不是同一画面，暗角/色偏对比就失去意义）。
    // 不设该环境变量时这段完全不执行，默认演出照常推进。
    if (!frozen_once_) {
        if (const char* env = std::getenv("GAL_FREEZE"); env != nullptr && env[0] != '\0'
            && std::strcmp(env, "0") != 0) {
            stage_.update(dt);
            stage_.set_state(&runner_->state());
            frozen_once_ = true;
        }
    }
    if (frozen_once_) return;
    // 覆盖层/菜单/标题打开时冻结演出：否则开着自动去翻存档，回来剧情已经翻了半页。
    if (title_screen_ || game_menu_open_ || save_overlay_ || backlog_overlay_
        || settings_overlay_ || record_overlay_ || gallery_overlay_) return;

    // 演出确定性时钟：只在演出真正在跑（未被上面的冻结守卫拦下）时按 dt 累加。
    // 因此 snow_time_ 是「本局演出已播放时长」的确定函数——暂停即停、跳过/自动照常
    // 跟随、掉帧不会多走（dt 已 clamp），且与帧率/播放历史无关（消除读档漂移）。
    // 读档/新开局把它复位为 0（见 load_slot / new_game），从该节点确定性重放。
    snow_time_ += std::min(dt, 0.1f);
    // ★ rain_time_ 与 snow_time_ 同源（演出确定性时钟）：同步推进、同冻结守卫、同复位。
    //   修复此前 bug：rain_time_ 只在 draw_rain() 被读取却从没被推进 → 恒为 0，导致
    //   evaluate_rain 在 t=0 时大部分雨滴被 start_delay 门控挡住、几乎不画（真机像素 diff
    //   有雨 vs 无雨只差 8 像素）。与雪同一处推进，保证两套天气演出时钟一致。
    rain_time_ += std::min(dt, 0.1f);

    stage_.update(dt);
    game::mark_stage_line(*runner_, read_marks_, &marked_serial_);
    // 当前场景算"已到达"：先记账再落盘，退出时统一持久化。
    read_marks_.mark_progress(
        game::ReadMarkStore::progress_key(runner_->scene_id(), runner_->node_id()));

    // Wait 指令：递减剩余时间，到 0 自动越向下一条指令。
    if (runner_->state().wait_remaining_ms > 0.0) {
        const bool waiting = runner_->tick_wait(static_cast<double>(dt) * 1000.0);
        stage_.set_state(&runner_->state());
        if (waiting) return;
    }

    // 跳过已读：按住 Ctrl 连续越过「上次启动前读过」的内容。
    stage_.set_skip_active(skip_held_ || hud_skip_);
    if (skip_held_ || hud_skip_) {
        game::skip_read_lines(stage_, *runner_, settings_, read_marks_, &marked_serial_);
    }

    // 自动播放 / 选项确认产生的推进请求
    game::drain_stage_request(stage_, *runner_);

    auto commands = runner_->drain_audio_commands();
    if (!commands.empty()) audio_.consume(commands, resources_);

    // 自动存档：节点一变就覆盖槽位 0。失败不打断演出，只提示一次。
    std::string auto_save_error;
    game::auto_save_on_node_change(saves_, project_.name, *runner_, &last_auto_node_,
                                   &auto_save_error);
    if (!auto_save_error.empty()) notify("自动存档失败：" + auto_save_error);

    if (runner_->state().finished) end_card_shown_ = true;
}

// ---------------------------------------------------------------------------
// 绘制
// ---------------------------------------------------------------------------

void PlayerApp::draw() {
    if (title_screen_) {
        draw_title();
    } else {
        draw_stage();
    }
    if (end_card_shown_) draw_end_card();
    if (save_overlay_) draw_save_overlay();
    if (backlog_overlay_) draw_backlog_overlay();
    if (settings_overlay_) draw_settings_overlay();
    if (record_overlay_) draw_record_overlay();
    if (gallery_overlay_) draw_gallery_overlay();
    if (pending_page_ != game::PageMenu::None) {
        const game::PageMenu action = pending_page_;
        pending_page_ = game::PageMenu::None;
        apply_page_menu(action);
    }
    if (!title_screen_ && game_menu_open_) {
        const game::GameMenuAction action = game::draw_game_menu(
            theme_, runner_ != nullptr, /*can_back_to_title=*/true, &project_.ui);
        switch (action) {
            case game::GameMenuAction::Resume:
                game_menu_open_ = false;
                break;
            case game::GameMenuAction::Save:
            case game::GameMenuAction::Load:
                game::set_save_load_mode(action == game::GameMenuAction::Load);
                // 存/读走同一个存档窗口：读档失败时窗口保持打开，玩家可重试。
                game_menu_open_ = false;
                save_overlay_ = true;
                break;
            case game::GameMenuAction::Settings:
                game_menu_open_ = false;
                settings_overlay_ = true;
                break;
            case game::GameMenuAction::Gallery:
                game_menu_open_ = false;
                gallery_overlay_ = true;
                break;
            case game::GameMenuAction::BackToTitle:
                back_to_title();
                break;
            case game::GameMenuAction::Quit:
                // 与 Esc 同语义：置空 runner 交给主循环收尾
                {
                    SDL_Event quit{};
                    quit.type = SDL_EVENT_QUIT;
                    SDL_PushEvent(&quit);
                }
                break;
            case game::GameMenuAction::None:
                break;
        }
    }
}

void PlayerApp::draw_title() {
    // 标题画面也要显示 notify 提示：读档失败、工程回退等消息只写在
    // splash_message_ 里，漏掉这一段玩家就永远看不到原因。
    if (!splash_message_.empty()) {
        ImGui::SetNextWindowPos(ImVec2(16.0f, 12.0f));
        ImGui::Begin("##title_splash", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove
                         | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize
                         | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoBackground);
        ImGui::TextDisabled("%s", splash_message_.c_str());
        ImGui::End();
    }

    game::TitleScreenInfo info;
    info.game_title = project_.name;
    info.version = project_.version;
    info.has_continue = continue_slot_ >= 0;
    info.continue_hint = continue_hint_;

    switch (game::draw_title_screen(info, theme_, &project_.ui)) {
        case game::TitleAction::NewGame:
            new_game();
            break;
        case game::TitleAction::Continue:
            // 读档失败（存档损坏等）留在标题画面，notify 已给出原因。
            if (continue_slot_ >= 0 && load_slot(continue_slot_)) {
                title_screen_ = false;
            }
            break;
        case game::TitleAction::Settings:
            settings_overlay_ = true;
            break;
        case game::TitleAction::Gallery:
            gallery_overlay_ = true;
            break;
        case game::TitleAction::Quit: {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
            break;
        }
        case game::TitleAction::None:
            break;
    }
}

void PlayerApp::draw_stage() {
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoCollapse
        | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove
        | ImGuiWindowFlags_NoBringToFrontOnFocus;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##player_stage", nullptr, flags);
    ImGui::PopStyleVar();

    stage_.draw();

    // 确定性下雪：默认关闭。打开后盖在舞台之上，按演出时钟画出整片雪。
    if (snow_enabled_) draw_snow();

    // 确定性下雨：默认关闭。打开后盖在舞台之上（和雪一样），按演出时钟画出雨丝。
    if (rain_enabled_) draw_rain();

    const ImGuiIO& io = ImGui::GetIO();
    const bool overlay_open = title_screen_ || game_menu_open_ || save_overlay_
        || settings_overlay_ || backlog_overlay_ || record_overlay_;
    if (!overlay_open && !end_card_shown_ && io.MouseClicked[ImGuiMouseButton_Left]) {
        const ImVec2 window_pos = ImGui::GetWindowPos();
        const ImVec2 local(io.MousePos.x - window_pos.x, io.MousePos.y - window_pos.y);
        // 先判功能栏：否则点「存档」会顺带推进一句对白。
        if (stage_.click_hud(local)) {
            // 功能栏点击已被消费
        } else if (stage_.handle_click(local)) {
            game::drain_stage_request(stage_, *runner_);
        }
    }

    if (!splash_message_.empty()) {
        ImGui::SetCursorScreenPos(
            ImVec2(ImGui::GetWindowPos().x + 16.0f, ImGui::GetWindowPos().y + 12.0f));
        ImGui::TextDisabled("%s", splash_message_.c_str());
        ImGui::Dummy(ImVec2(1.0f, 1.0f));
    }

    ImGui::End();
}

void PlayerApp::draw_snow() {
    // 确定性下雪：粒子位置是 snow_time_（演出确定性时钟）的解析函数（见 snow_particle.h），
    // 无跨帧累积状态，同 t 可精确复现。
    // 舞台矩形直接复用 RuntimeStage 实际渲染的那一个（stage_rect），不再按 io.DisplaySize
    // 自算 16:9 居中——否则非 16:9 窗口 / 有 chrome / 极小窗 clamp 时，雪会与背景/立绘错位。
    ImVec2 stage_min, stage_max;
    if (!stage_.stage_rect(&stage_min, &stage_max)) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    game::SnowParticles::draw(dl, stage_min, stage_max, snow_time_);
}

void PlayerApp::draw_rain() {
    // 确定性下雨：雨丝位置是 rain_time_（演出确定性时钟）的解析函数（见 rain_model.h），
    // 无跨帧累积状态，同 t 可精确复现。舞台矩形复用 RuntimeStage 实际渲染的那一个
    //（stage_rect），与雪/背景/立绘同取景。
    ImVec2 stage_min, stage_max;
    if (!stage_.stage_rect(&stage_min, &stage_max)) return;

    ImDrawList* dl = ImGui::GetForegroundDrawList();
    // wind：雨丝斜向比例（0=垂直，>0 向右斜）。
    const float wind = 0.12f;
    game::RainParticles::draw(dl, stage_min, stage_max, rain_time_, wind);
}

void PlayerApp::draw_end_card() {
    // 结局卡也走全屏页语言：半透明深蓝（与 Esc 暂停同一份 Overlay 底），
    // 条目用 page_menu_entry——不再是"ui_kit 浮动窗 + 默认控件"的第三套观感。
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;
    const game::PageMetrics m = game::page_metrics(view.x, view.y);
    if (!game::begin_page("##end_card", nullptr, nullptr, theme_, m,
                          game::PageHeaderStyle::Overlay)) {
        return;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    // “— 完 —”：居中 + 字距，与页面大标题同一排版手法。
    const char* label = "— 完 —";
    const float size = std::clamp(view.y * 0.055f, 22.0f, 44.0f);
    const float label_w = game::draw::text_width(font, size, label)
                          + std::strlen(label) * size * 0.18f;
    const float top = view.y * 0.26f;
    game::draw::draw_spaced_text(dl, font, size, ImVec2((view.x - label_w) * 0.5f, top),
                                 IM_COL32(255, 255, 255, 235), label, size * 0.18f);

    struct EndEntry {
        const char* id;
        const char* label;
        std::function<void()> run;
    };
    const EndEntry entries[] = {
        {"##end_restart", "重新开始", [this] { new_game(); }},
        {"##end_backlog", "回看", [this] { backlog_overlay_ = true; }},
        {"##end_quit",
         "退出",
         [this] {
             // 与 Esc 同语义：置空 runner 交给主循环收尾
             SDL_Event quit{};
             quit.type = SDL_EVENT_QUIT;
             SDL_PushEvent(&quit);
         }},
    };
    const float w = std::clamp(view.x * 0.26f, 220.0f, 380.0f);
    const float h = std::clamp(view.y * 0.058f, 36.0f, 52.0f);
    const float gap = std::clamp(view.y * 0.012f, 8.0f, 14.0f);
    float y = top + size * 1.8f;
    for (const EndEntry& entry : entries) {
        if (game::page_menu_entry_button(entry.id, ImVec2((view.x - w) * 0.5f, y),
                                         ImVec2((view.x + w) * 0.5f, y + h), entry.label,
                                         nullptr, true)) {
            entry.run();
        }
        y += h + gap;
    }

    game::end_page();
}

void PlayerApp::draw_save_overlay() {
    if (!game::begin_save_window(&save_overlay_, "存档", theme_, &project_.ui)) return;

    game::SaveGridCallbacks callbacks;
    callbacks.on_save = [this](int slot) { save_slot(slot); };
    callbacks.on_load = [this](int slot) {
        // 读档失败时保留存档窗口，让玩家能重试或换槽位。
        if (load_slot(slot)) save_overlay_ = false;
    };
    game::draw_save_grid(saves_, resources_, textures_, callbacks, game::kManualSlotCount,
                         &save_sort_, theme_, &project_.ui, project_.name);

    game::end_save_window(&save_overlay_, "F5 快存 / F9 快读（16 号槽）", &save_sort_,
                          theme_, &project_.ui,
                          [this](game::PageMenu action) { handle_page_menu(action); });
}

void PlayerApp::draw_backlog_overlay() {
    static const std::vector<game::BacklogEntry> empty;
    const std::vector<game::BacklogEntry>& entries =
        runner_ != nullptr ? runner_->backlog() : empty;
    game::draw_backlog_window(&backlog_overlay_, entries, theme_, &project_.ui, "H 开关");
}

void PlayerApp::draw_settings_overlay() {
    // 标题画面也能开设置，但那时没有可存的进度：不给底栏跳转能力，
    // SAVE/LOAD/RECORD/TITLE/QUIT 会画成禁用态，而不是"点了没反应"。
    const bool in_game = !title_screen_ && runner_ != nullptr;
    game::PageMenuHandler menu;
    if (in_game) menu = [this](game::PageMenu action) { handle_page_menu(action); };
    game::draw_settings_window(&settings_overlay_, settings_, &settings_dirty_, theme_,
                               &project_.ui, [this] { apply_settings(); gal::game::apply_window_mode(host_.window(), settings_); },
                               [this] { persist_settings(); }, "F1 开关此界面", menu);
}

void PlayerApp::draw_record_overlay() {
    int completion = 0;
    const std::vector<game::RecordRow> rows = record_rows(&completion);
    game::draw_record_page(&record_overlay_, rows, completion, theme_, &project_.ui,
                           [this](game::PageMenu action) { handle_page_menu(action); });
}

void PlayerApp::draw_gallery_overlay() {
    game::GalleryPageParams params;
    params.visible = &gallery_overlay_;
    params.tab = &gallery_tab_;
    params.layout = &project_.ui;
    params.resources = &resources_;
    params.textures = &textures_;
    params.menu = [this](game::PageMenu action) { handle_page_menu(action); };
    game::draw_gallery_page(theme_, project_, gallery_, params);
}

void PlayerApp::close_overlays() {
    save_overlay_ = false;
    settings_overlay_ = false;
    backlog_overlay_ = false;
    record_overlay_ = false;
    gallery_overlay_ = false;
}

void PlayerApp::handle_page_menu(game::PageMenu action) { pending_page_ = action; }

void PlayerApp::apply_page_menu(game::PageMenu action) {
    switch (action) {
        case game::PageMenu::Save:
        case game::PageMenu::Load:
            // 标题画面也能打开设置页，但那里没有存读档对象：宁可不响应，
            // 也不能让玩家点出一个"SAVE 点了没反应"的页面。
            if (runner_ == nullptr || title_screen_) break;
            close_overlays();
            game::set_save_load_mode(action == game::PageMenu::Load);
            save_overlay_ = true;
            break;
        case game::PageMenu::Config:
            close_overlays();
            settings_overlay_ = true;
            break;
        case game::PageMenu::Record:
            close_overlays();
            game::set_record_scroll(0);
            record_overlay_ = true;
            break;
        case game::PageMenu::Title:
            close_overlays();
            back_to_title();
            break;
        case game::PageMenu::Quit: {
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
            break;
        }
        default: // None / Back：Back 由各页面自己关窗
            break;
    }
}

std::vector<game::RecordRow> PlayerApp::record_rows(int* completion_percent) const {
    std::vector<game::RecordRow> rows;
    rows.reserve(project_.scenes.size());
    int visited = 0;
    for (const ir::Scene& scene : project_.scenes) {
        const std::string scene_title = scene.title.empty() ? scene.id : scene.title;
        for (const ir::Node& node : scene.nodes) {
            const bool seen = read_marks_.progress_seen(
                game::ReadMarkStore::progress_key(scene.id, node.id));
            game::RecordRow row;
            row.no = static_cast<int>(rows.size()) + 1;
            // 只有一个场景时不必每行都重复场景名，多场景才加前缀。
            const std::string node_title = node.title.empty() ? node.id : node.title;
            row.title = project_.scenes.size() > 1 ? scene_title + " · " + node_title
                                                   : node_title;
            row.detail = seen ? "已到达" : "未到达";
            row.unlocked = seen;
            if (seen) ++visited;
            rows.push_back(std::move(row));
        }
    }
    if (completion_percent != nullptr) {
        *completion_percent = rows.empty()
                                  ? 0
                                  : static_cast<int>(visited * 100 / static_cast<int>(rows.size()));
    }
    return rows;
}

// ---------------------------------------------------------------------------
// 存读档
// ---------------------------------------------------------------------------

void PlayerApp::save_slot(int slot) {
    if (runner_ == nullptr) return;
    const std::string error = game::save_runner_to_slot(saves_, slot, project_.name, *runner_);
    notify(error.empty() ? ("已存档到槽位 " + std::to_string(slot))
                         : ("存档失败: " + error));
}

bool PlayerApp::load_slot(int slot) {
    if (runner_ == nullptr) runner_ = std::make_unique<game::StoryRunner>(project_);
    const std::string error = game::load_runner_from_slot(saves_, slot, *runner_, project_.name);
    if (!error.empty()) {
        notify("读档失败: " + error);
        return false;
    }
    stage_.set_state(&runner_->state());
    end_card_shown_ = false;
    marked_serial_ = 0;
    // 演出确定性时钟归零：读档把故事时钟跳到该节点，雪也从该节点确定性重放，
    // 不再携带读档前随播放历史漂移的累加值（消除"读档不复现"）。
    snow_time_ = 0.0f;
    // 读档落到某节点后，自动存档应重新对齐到该节点，否则下一帧会立刻覆盖自动档。
    last_auto_node_ = runner_->node_id();
    notify("已读档自槽位 " + std::to_string(slot));
    return true;
}

// ---------------------------------------------------------------------------
// 设置与已读标记（与编辑器同一套语义，见 editor_app.cpp 的对应实现）
// ---------------------------------------------------------------------------

void PlayerApp::notify(const std::string& message) {
    splash_message_ = message;
    splash_timer_ = 4.0f;
}

void PlayerApp::load_settings() {
    std::string error;
    settings_ = game::GameSettings::load_from_file("saves/settings.json", &error);
    if (!error.empty()) notify("设置读取: " + error);
}

void PlayerApp::apply_settings() {
    settings_.clamp();
    game::apply_settings_to_runtime(settings_, stage_, audio_);
}

void PlayerApp::persist_settings() {
    std::string error;
    if (!settings_.save_to_file("saves/settings.json", &error)) {
        notify("设置保存失败: " + error);
    }
}

void PlayerApp::load_read_marks() {
    read_marks_.load("saves/read_marks.json");
}

void PlayerApp::persist_read_marks() {
    read_marks_.commit_session();
    read_marks_.persist("saves/read_marks.json");
}

// ---------------------------------------------------------------------------
// 主循环
// ---------------------------------------------------------------------------

void PlayerApp::request_screenshot(const std::string& png_path, float warmup_sec) {
    // 记下目标路径，并在 host 的 post_render_hook（帧已画到 back buffer、swap 之前）触发
    // capture_frame_png()。hook 机制见 sdl_imgui_host.h：这是读 framebuffer 的唯一正确时机。
    // warmup_sec：演出时钟 snow_time_ 推进到该值后才真正落盘（默认 0=首个渲染帧）。
    // 设 >0 可抓「雪/雨铺开后」的画面——首帧大部分粒子尚未出生（start_delay 0~2s），雪很少。
    screenshot_path_ = png_path;
    screenshot_warmup_ = warmup_sec;
    screenshot_done_ = false;
    host_.set_post_render_hook([this] { capture_frame_png(); });
}

void PlayerApp::capture_frame_png() {
    // 读 GL 默认 framebuffer（此刻已是本帧完整画面：背景+立绘+雪/雨+滤镜+UI）。
    // glReadPixels 原点在左下、行序下→上，min_png::write_png 要上→下，故读完翻转行序。
    if (screenshot_path_.empty() || screenshot_done_) return;
    // 预热门控：hook 每帧都触发，但演出时钟还没推进到 warmup 目标时不落盘——
    // 让雪/雨有时间铺满屏幕（start_delay 错开出生），再抓「全面铺开」的观感帧。
    // snow_time_ 只在演出真正运行时推进（见 update()），故这里是演出时间的确定门槛。
    if (snow_time_ < screenshot_warmup_) return;

    GLint viewport[4] = {0, 0, 0, 0};
    glGetIntegerv(GL_VIEWPORT, viewport);
    const int w = viewport[2], h = viewport[3];
    if (w <= 0 || h <= 0) return;

    // GL_PACK_ALIGNMENT 默认 4；RGBA 每行 w*4 字节恒为 4 的倍数，无需改对齐。
    std::vector<std::uint8_t> px(size_t(w) * h * 4);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data());

    // 翻转行序：GL 第 0 行是屏幕最底 → PNG 第 0 行应是屏幕最顶。
    std::vector<std::uint8_t> flipped(px.size());
    const size_t row = size_t(w) * 4;
    for (int y = 0; y < h; ++y) {
        std::memcpy(flipped.data() + size_t(y) * row,
                    px.data() + size_t(h - 1 - y) * row, row);
    }

    if (png::write_png(screenshot_path_, w, h, flipped)) {
        screenshot_done_ = true;
        SDL_Log("[screenshot] 已保存 %s (%dx%d)", screenshot_path_.c_str(), w, h);
    } else {
        SDL_Log("[screenshot] 写 PNG 失败: %s", screenshot_path_.c_str());
    }
}

void PlayerApp::run() {
    if (!host_.ready()) return;

    bool running = true;
    SDL_Event event;
    while (running) {
        const float now = static_cast<float>(SDL_GetTicks()) / 1000.0f;
        const float dt = last_frame_time_ == 0.0f ? 1.0f / 60.0f : (now - last_frame_time_);
        last_frame_time_ = now;

        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL3_ProcessEvent(&event);
            handle_event(event, &running);
        }

        const bool* keys = SDL_GetKeyboardState(nullptr);
        skip_held_ = keys != nullptr
            && (keys[SDL_SCANCODE_LCTRL] || keys[SDL_SCANCODE_RCTRL]);

        // 提示自动消退：否则「已存档到槽位 3」会一直贴在右上角。
        if (splash_timer_ > 0.0f) {
            splash_timer_ -= dt;
            if (splash_timer_ <= 0.0f) splash_message_.clear();
        }

        audio_.tick();
        update(std::min(dt, 0.1f));
        // 演出确定性时钟不再在这里逐帧累加：snow_time_ 已移入 update()，跟在冻结守卫
        // 之后，只在演出真正运行时推进（暂停/菜单/标题即停），见 update()。

        host_.begin_frame();
        draw();
        host_.end_frame(theme_.color(gal::ui::ThemeColor::BgApp));

        // --screenshot 模式：首个渲染帧已在 post_render_hook 里落盘（capture_frame_png），
        // 立刻退出主循环——不进交互、不需要鼠标，供沙箱/CI 拿真机画面做视觉冒烟。
        if (screenshot_done_) break;
    }
}

} // namespace gal::player
