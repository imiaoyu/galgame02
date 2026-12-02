#pragma once

#include "gal/editor/app/preview_panel.h"
#include "gal/editor/core/app_context.h"
#include "gal/editor/core/export_check.h"
#include "gal/editor/panel/panel_registry.h"
#include "gal/editor/ui/expression.h"
#include "gal/editor/ui_imgui/asset_browser_panel.h"
#include "gal/editor/ui_imgui/dock_host.h"
#include "gal/editor/ui_imgui/inspector_panel.h"
#include "gal/editor/ui_imgui/node_graph_panel.h"
#include "gal/ui_imgui/theme_manager.h"
#include "gal/editor/ui_imgui/ui_designer_panel.h"
#include "gal/editor/ui_imgui/validation_panel.h"

#include "gal/game/audio_bus.h"
#include "gal/game/game_settings.h"
#include "gal/game/read_marks.h"
#include "gal/game/record_page.h"
#include "gal/game/resource_manager.h"
#include "gal/game/runtime_stage.h"
#include "gal/game/save_overlay.h"
#include "gal/game/save_system.h"
#include "gal/game/story_runner.h"
#include "gal/game/texture_manager.h"
#include "gal/ui_imgui/sdl_imgui_host.h"
#include "gal/ir/ir_document.h"

#include <SDL3/SDL_dialog.h> // 原生打开/另存为对话框（SDL3 自带，无需第三方库）

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace gal::editor::app {

// 前向声明：实现位于 editor_app.cpp，用 unique_ptr 持有以避免头文件暴露与全局裸指针
class IrNodeProvider;
class ConsolePanel;

// 编辑器外壳：SDL3 + OpenGL 上下文 + ImGui 生命周期 + 主循环。
// 双模式：
//   编辑模式 —— 停靠面板（工程树 / 节点图 / 舞台预览 / 剧情编辑 / 资源 / 校验 / 控制台）
//   游戏模式 —— 全屏 RuntimeStage 演出，验证"编辑→保存→运行→分支→存档"闭环
class EditorApp {
public:
    EditorApp();
    ~EditorApp();

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    bool initialize(const std::string& title);
    // 启动即加载磁盘上已有的真实工程（失败则回退示例工程，不让编辑器空白）
    bool initialize(const std::string& title, const std::string& project_path);
    void run();
    void shutdown();

    core::AppContext& context() { return context_; }
    const ir::Project& project() const { return project_; }

    // ---- 编辑操作：工程树 / 菜单栏 / 快捷键共用同一套入口 ----
    void switch_scene(const std::string& scene_id);
    void create_scene();
    void delete_scene(const std::string& scene_id);
    void set_entry_scene(const std::string& scene_id);
    void create_node(ir::ActionType type);
    void delete_selected_node();
    void duplicate_selected_node();
    void run_from_node(const std::string& scene_id, const std::string& node_id);
    // 选中节点并把节点图视图移到它上面（校验面板点击问题行时用）
    void focus_node(const std::string& scene_id, const std::string& node_id);

private:
    void draw_menu_bar();
    void register_default_panels();

    // 游戏模式控制
    void enter_game(const std::string& scene_id = {}, const std::string& node_id = {});
    void exit_game();
    void update_game(float dt);
    void draw_game();
    void save_game(int slot);
    bool load_game(int slot); // 失败返回 false，调用方据此决定是否关闭存档页
    // 游戏内多槽位存读档界面（Tab 呼出）。16 槽位网格 + 背景缩略图。
    void draw_save_overlay();
    void draw_record_overlay();
    // 全屏页底栏路由（SAVE/LOAD/CONFIG/RECORD/TITLE/QUIT），与播放器同一套语义。
    // 底栏点击先记下来，等本帧所有页面画完再切换：否则同一帧会同时存在
    // 两个全屏页（旧页内容会从新页底色下透出来，且有两组可点区域）。
    void handle_page_menu(gal::game::PageMenu action);
    void apply_page_menu(gal::game::PageMenu action);
    void close_overlays();
    std::vector<gal::game::RecordRow> record_rows(int* completion_percent) const;
    // 回看（H 呼出）：倒序展示已播放对白。
    void draw_backlog_overlay();
    // 设置（F1 呼出）：三通道音量、文字速度、自动播放间隔。
    void draw_settings_overlay();
    void save_project();
    // 打开/另存为：弹原生文件对话框，结果在主循环里消费（见 poll_pending_dialog）
    void open_project_dialog();
    void save_project_as_dialog();
    // 从磁盘加载工程并完成切换清理（清命令历史/选区/推进代次/注册资源），失败弹控制台日志
    bool load_project_from_disk(const std::string& path);
    // 校验后把工程写到指定路径（save_project 与另存为共用），成功则更新 project_path_
    void do_save_project_to(const std::string& path);
    // 让工程「自包含」：把 project.resources 引用的素材文件，从当前 assets 根复制到
    // 新工程目录下的 assets/。解决「非程序员把模板工程另存到别处/发给别人后，因为
    // 那边没有 assets/，背景立绘全退化成占位色块」——保存即把依赖素材带进工程目录。
    // 容错：单文件复制失败只记日志，绝不阻断保存（工程 JSON 已落盘）。
    // 只在「目标 assets 里还没有该文件」时复制（copy_if_different 语义），不覆盖作者改过的素材。
    void ensure_project_assets_selfcontained(const std::string& path);
    // 记住最近打开的工程路径（去重、置顶、封顶）
    void push_recent_path(const std::string& path);
    // 每帧检查文件对话框是否已返回路径，有则执行加载/另存
    void poll_pending_dialog();
    // 运行校验并把结果写进控制台；返回错误数
    std::size_t validate_and_log();
    // 工程自上次保存/载入后是否被改过（比较命令历史长度与保存时的基线）。
    // 导出前用它判断「要不要先提示保存」：打包读的是磁盘上的 project.gal.json，
    // 未保存的改动不会进包，必须拦一道。
    bool has_unsaved_changes() const;
    void log_console(const std::string& line);
    void reset_after_project_change();

    // ---- 切换工程前的「未保存改动」确认门 ----
    // 任何会替换当前工程的动作（打开/新建/载入示例/最近打开）先走 request_project_switch：
    // 干净则立即执行；有未保存改动则暂存到 pending_switch_，弹模态确认，作者点「继续」才执行。
    // 避免「改了没保存，一点打开工程改动全丢」——公开前必修的数据丢失风险。
    void request_project_switch(std::function<void()> action, const char* what);
    void draw_switch_confirm_modal();
    void execute_pending_switch();
    // 按当前 project_path_ 推导 assets 根，同时同步给 ResourceManager（运行时解析）与
    // 资源面板（导入落点）。切换/打开/保存/新建后都要调用，保证三者同一个根。
    void sync_asset_root();

    // 新建工程：菜单入口打开模态向导，向导内「创建」走 create_new_project。
    // 向导与逻辑分离：create_new_project 只碰工程数据 + 复用 reset 流程，便于复用/测试。
    void open_new_project_wizard();
    void draw_new_project_wizard();
    void create_new_project(const std::string& name, const std::string& scene_title,
                            bool opening_say, int template_index = 0);

    // 导出向导：菜单入口打开模态弹窗，向导内「一键导出」走 run_export()。
    // 编辑器只负责校验 + 调 tools/export_player.py 子进程，不在 C++ 里重写打包。
    void open_export_wizard();
    void draw_export_wizard();
    // 导出前校验：返回是否有阻断项（缺构建/调试 CRT/无 Python）。结果写进 export_check_log_。
    bool run_export_preflight();
    // 在后台线程里调 python tools/export_player.py，输出重定向进 export_log_。
    void run_export();
    // 用系统文件管理器打开导出目录（ShellExecuteExW，无第三方依赖）
    void open_export_folder();

    // ---- 玩家侧设置与已读标记 ----
    void load_settings();
    void apply_settings();
    void persist_settings();
    void load_read_marks();
    void persist_read_marks();

    core::AppContext context_;
    panel::PanelRegistry panels_;
    gal::ui_imgui::SdlImguiHost host_;
    gal::ui_imgui::ThemeManager theme_;
    ui_imgui::DockHost dock_;
    ui::SimpleEvaluator evaluator_;

    // 引擎文档（唯一真相源）：先声明，runner_ 持有它的引用
    ir::Project project_;
    std::unique_ptr<game::StoryRunner> runner_;
    game::RuntimeStage stage_;
    game::ResourceManager resources_;
    game::TextureManager textures_;
    // 资源加载失败只警告一次的集合（stage 纹理回调每帧触发，避免刷屏）。与播放器一致。
    std::set<std::string> warned_missing_;

    // -- 截图冒烟（验证/CI 用，不设环境变量时全为空/false，行为不变）：
    // GAL_EDITOR_AUTORUN=1 启动即自动进游戏态（免点 F5）；GAL_EDITOR_SHOT=path 在演出
    // 时钟推进到 GAL_EDITOR_WARMUP 秒后抓一帧存 PNG 并退出。用于端到端确认编辑器预览
    // 渲染（背景/立绘是否正常），与播放器 --screenshot 同一套 post_render_hook 机制。
    std::string screenshot_path_;
    bool screenshot_done_ = false;
    float screenshot_warmup_ = 0.0f;
    float editor_time_ = 0.0f;          // 编辑器演出时钟（进游戏态后累加），供截图预热门控
    int screenshot_frame_ = 0;          // 每帧都累加的帧计数：编辑态 editor_time_ 不前进，
                                        // 靠它保证「停靠布局建立后」才抓，避免第一帧抓到空画布。
    bool autorun_pending_ = false;      // GAL_EDITOR_AUTORUN=1：初始化完成即自动进游戏态

    // 由 SdlImguiHost 的 post_render_hook 在「帧已画到 back buffer、swap 之前」调用：
    // 读 GL framebuffer（下→上，翻转行序）→ min_png 编码落盘。成功后置 screenshot_done_。
    void capture_frame_png();
    game::AudioBus audio_;
    game::SaveSystem saves_;
    game::GameSettings settings_;

    // 按实例生命周期持有，避免 static provider / 全局裸指针的悬空引用
    std::unique_ptr<IrNodeProvider> node_provider_;
    ConsolePanel* console_panel_ = nullptr; // 所有权在 panels_ 注册表，此处仅缓存裸指针
    ui_imgui::NodeGraphPanel* node_graph_ = nullptr;
    ui_imgui::UiDesignerPanel* ui_designer_ = nullptr; // 所有权在 panels_ 注册表，此处仅缓存裸指针
    ui_imgui::AssetBrowserPanel* asset_browser_ = nullptr; // 同上，用于同步 assets 根
    ui_imgui::ValidationPanel* validation_ = nullptr;
    std::vector<std::string> pending_logs_; // 面板创建前的日志缓冲

    // 已读标记（跳过已读）。分层语义见 ReadMarkStore 头注释。
    game::ReadMarkStore read_marks_;
    std::uint64_t marked_serial_ = 0;     // 已记录过的 line_serial，避免重复入集合
    bool skip_held_ = false;              // 本帧是否按住跳过键
    bool hud_skip_ = false;               // 功能栏「跳过」的常开状态
    bool settings_dirty_ = false;

    // 上次自动存档时的节点：节点一变就覆盖槽位 0。空串表示还没存过。
    std::string last_auto_node_;
    game::SaveSortMode save_sort_ = game::SaveSortMode::BySlot;

    bool game_mode_ = false;
    bool save_overlay_ = false;
    bool backlog_overlay_ = false;
    bool settings_overlay_ = false;
    bool record_overlay_ = false;
    game::PageMenu pending_page_ = game::PageMenu::None;
    float last_frame_time_ = 0.0f;
    std::string status_message_;

    // ---- 工程文件 ----
    // 当前工程所在磁盘路径。空串 = 从未保存/载入（如首次启动的示例工程），
    // 此时 Ctrl+S 会退化为「另存为」弹窗，而不是写死到相对 cwd 的 project.gal.json。
    std::string project_path_;
    std::vector<std::string> recent_paths_; // 最近打开，recent_paths_[0] 最新
    std::string pending_startup_path_;      // 用路径构造时，延到 initialize() 里加载（那时控制台才就绪）

    // 工程是否被改过（导出向导的「先保存」判断用）。
    // 用单调计数而不是 history_size()：undo 会把栈变短，会被误判成"没改过"。
    // 这里统计进过命令总线的次数，保存/载入/新建时把基线同步成当前值。
    std::uint64_t edit_generation_ = 0;
    std::uint64_t saved_edit_generation_ = 0;

    // 切换工程确认门：pending_switch_ 非空表示有等待作者确认的切换动作。
    bool switch_confirm_open_ = false;
    std::function<void()> pending_switch_;
    std::string pending_switch_what_;

    // ---- 新建工程向导（一个模态弹窗内搞定，不分页）----
    // 字段用 std::string + imgui_stdlib（已在 CMake 编入），避免定长 char 缓冲截断中文。
    bool new_project_wizard_open_ = false;
    std::string new_project_name_ = "未命名工程"; // 工程名，默认占位
    std::string new_project_scene_ = "第一幕";    // 初始场景显示名（id 固定为 main）
    bool new_project_opening_say_ = true;         // 是否给初始节点放一句可改的开场对白
    int new_project_template_ = 0;                // 起始模板：0=空白工程，1=多结局模板

    // ---- 导出向导（一个模态弹窗：说明 + 校验 + 一键导出 + 打开文件夹）----
    // 打包逻辑全在 tools/export_player.py，编辑器只做「校验 + 调脚本 + 展示产物」。
    enum class ExportPhase { Idle, Exporting, Done, Failed };
    bool export_wizard_open_ = false;
    ExportPhase export_phase_ = ExportPhase::Idle;
    std::string export_log_;            // 脚本输出（UTF-8），导出中逐行追加显示
    std::string export_check_log_;      // 导出前校验结论（每行一条）
    std::string export_output_dir_;     // 预估/实际的 dist/<工程名>，用于「打开文件夹」
    std::string export_engine_root_;    // engine 根目录（含 tools/ 与 dist/ 的那一级）
    bool export_debug_crt_ = false;     // gal_player.exe 是否依赖调试运行库（坏包）
    bool export_has_python_ = false;    // PATH 里能否找到 python.exe
    bool export_blocked_ = false;       // 校验未过：一键导出按钮置灰
    std::thread export_thread_;         // 后台跑脚本，避免 fork 子进程阻塞主循环
    std::mutex export_log_mutex_;       // 后台线程写 export_log_ / 主线程读
    std::atomic<bool> export_running_{false};
    std::atomic<int> export_exit_code_{-1};

    // 文件对话框是异步的，回调可能在不同线程触发，绝不能在回调里直接改 project_
    // （面板/runner 都持有它的引用与裸指针）。这里只把选中的路径原子地搬回主线程，
    // 由 run() 每帧 poll_pending_dialog() 在主线程完成加载/另存。
    // kind 在「发起对话框」时于主线程记下，回调只负责写路径 + 置标志。
    enum class PendingDialogKind { None, Open, SaveAs };
    static constexpr std::size_t kDialogPathCap = 1024;
    struct PendingDialogResult {
        // 回调线程先写 path 再置 ready(release)，主线程读到 ready(acquire) 后再读 path，
        // 这对 release/acquire 建立先序，普通数组即可，不需要原子数组（MSVC 不支持）。
        char path[kDialogPathCap] = {};
        std::atomic<bool> ready{false};
    };
    PendingDialogResult dialog_result_;
    PendingDialogKind pending_dialog_kind_ = PendingDialogKind::None;
    static void SDLCALL dialog_callback(void* userdata, const char* const* filelist, int filter);

};

} // namespace gal::editor::app
