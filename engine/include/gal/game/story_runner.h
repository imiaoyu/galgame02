#pragma once

// ---------------------------------------------------------------------------
// 剧情执行器（纯逻辑层）。
//   - 只依赖 IR 数据结构与 ExpressionEvaluator 接口，不引用 ImGui / SDL3 / Skia
//   - 上层渲染器只读 StageState，不反向驱动执行器内部状态
//   - Runner 持有 Project 的引用：调用方需保证 Project 的生命周期长于 Runner
// ---------------------------------------------------------------------------

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "gal/editor/ui/expression.h"
#include "gal/ir/ir_document.h"

namespace gal::game {

namespace expr = gal::editor::ui; // 表达式求值作用域/求值器（A-03/A-05 共用）

class GalleryStore;

// 执行器对外暴露的舞台状态。
struct StageState {
    std::string background_resource;               // 当前背景资源 id，空=无
    std::map<std::string, std::string> sprites;    // slot -> 资源 id，空值=隐藏
    std::map<std::string, double> sprite_fade_ms;  // slot -> 最近一次 Sprite 指令的 fade_ms
    std::string speaker;                           // 当前说话人，空=无对白
    std::string text;                              // 当前对白全文
    std::vector<ir::Choice> pending_choices;       // 非空=等待玩家选项
    bool waiting_for_advance = false;              // 对白逐字完成后等待点击
    bool finished = false;                         // 剧情结束
    // 每次进入 Say 单调递增，用于渲染层区分"文本相同但实为不同句"的对白。
    // 不参与存档（读档后从 1 重新计数不影响逐字机判定）。
    std::uint64_t line_serial = 0;
    // Wait 指令剩余等待毫秒；>0 时上层不应推进，由 update 递减到 0 后 advance。
    double wait_remaining_ms = 0.0;
};

// 回看条目：每次停在 Say 时记录一句，供「回看」界面倒序展示。
struct BacklogEntry {
    std::string speaker;
    std::string text;
};

// 执行器产生的音频指令；上层 AudioBus 每帧 drain 后自行消费。
struct AudioCommand {
    enum class Op { Play, Stop, Pause } op = Op::Play;
    std::string channel;    // bgm / sfx / voice
    std::string resource_id;
};

class StoryRunner {
public:
    explicit StoryRunner(const ir::Project& project);

    // 从 entry_scene / entry_node 开始，并跑到第一个"停"的状态。
    // 返回 false 表示入口场景或入口节点缺失。
    bool start();

    const StageState& state() const;
    // global 变量（进存档）。temp_ 前缀变量不在这里，用 temp_variables() 看。
    const std::map<std::string, std::string>& variables() const;
    // A-05 临时变量（temp_ 前缀，本次运行有效、不进存档）只读视图。
    const std::map<std::string, std::string>& temp_variables() const;
    // A-04 子图调用栈深度（跨场景 Call 压栈，End 弹栈 Return）。
    std::size_t call_stack_depth() const { return call_stack_.size(); }

    // waiting_for_advance 时先清掉对白再从当前 Say 的下一跳继续；
    // 非等待态则从当前 action_index 强制推进（Choice 等待期除外）。
    void advance();

    // 递减 Wait 剩余时间；到 0 时自动越向下一条指令。返回是否仍在等待。
    // 供上层每帧调用，避免直接修改 state() 的 const 引用。
    bool tick_wait(double dt_ms);

    // 选择 pending_choices[index] 并跳转；index 越界返回 false 且状态不变。
    bool choose(std::size_t index);

    // 从存档恢复，并跑到第一个"停"的状态（与 start() 一致的稳定态）。
    bool restore(const std::string& scene_id, const std::string& node_id,
                 std::size_t action_index,
                 const std::map<std::string, std::string>& variables);

    std::string scene_id() const;
    std::string node_id() const;
    std::size_t action_index() const;

    // 诊断用：当前节点 title。跳转目标缺失时该 title 为 "缺失节点"。
    std::string node_title() const;

    // ---- 画廊解锁(可选)----
    // 宿主注入后可自动记录:Background 切换 -> unlock_cg(resource_id);
    // End 指令 -> mark_ending(scene_id, node_id)。
    // 传 nullptr 回到"不记录"的旧行为;advance/choice/save 语义与是否注入无关。
    void set_gallery(GalleryStore* gallery) { gallery_ = gallery; }
    GalleryStore* gallery() const { return gallery_; }

    std::vector<AudioCommand> drain_audio_commands();

    // ---- 回看 ----
    // 按发生顺序返回，最多 kMaxBacklog 条；超限时丢弃最早的。
    // start() / restore() 会清空——读档后历史已经不再连续，保留会误导玩家。
    const std::vector<BacklogEntry>& backlog() const;
    void clear_backlog();
    static constexpr std::size_t kMaxBacklog = 500;

private:
    // 跨场景跳转 / 子图调用（A-04）+ 变量作用域（A-05）的内部支撑。
    struct CallFrame {
        std::string scene_id;
        std::string node_id;
        std::size_t action_index = 0;
    };
    bool jump_to(const std::string& target);
    bool locate_node(const std::string& scene_id, const std::string& node_id);
    void mark_missing(const std::string& node_id);
    void run_until_stop();
    bool evaluate_condition(const std::string& expression, bool* out) const;
    // A-05：把 global + temp_ 变量按字符串形态推断类型后注入表达式作用域（temp 优先）。
    void build_expression_scope(expr::ExpressionScope* scope) const;
    // 单个变量注入作用域：true/false -> bool，可解析数字 -> number，否则 -> string。
    static void inject_variable(const std::string& name, const std::string& value,
                                expr::ExpressionScope* scope);
    void push_backlog(const std::string& speaker, const std::string& text);
    // 解析 "scene://<场景>/<节点>" -> (场景, 节点)；非跨场景形态返回 false 并把 target 原样作为节点。
    static bool parse_scene_target(const std::string& target, std::string* scene_id, std::string* node_id);

    // A-05 变量作用域解析/赋值：temp_ 前缀走 temp 表（优先），否则走 global。
    const std::string* resolve_variable(const std::string& name) const;
    void set_variable(const std::string& name, const std::string& value);
    static constexpr const char* kTempPrefix = "temp_";

    const ir::Project& project_;

    std::string scene_id_;
    std::string node_id_;
    std::size_t action_index_ = 0;

    // A-05 变量作用域：global 持久化（进存档），temp_ 前缀变量只在本次运行有效。
    // temp 优先于 global 解析；新一次运行（start/restore）时清空 temp，
    // 跨场景 Call 期间保留（让子图能读到父图传入的 temp 实参）。
    std::map<std::string, std::string> temp_variables_; // temp_ 前缀：不进存档

    // A-04 子图调用返回栈：跨场景跳转（Call）时压入返回点，场景内 End 时弹栈 Return。
    std::vector<CallFrame> call_stack_;

    const ir::Node* current_node_ = nullptr;
    ir::Node missing_node_;             // 跳转失败时的诊断占位节点

    StageState state_;
    std::map<std::string, std::string> variables_;   // global：进存档
    std::vector<AudioCommand> audio_commands_;
    std::vector<BacklogEntry> backlog_;

    // 可空:未注入时不解锁任何画廊条目(向后兼容)。
    GalleryStore* gallery_ = nullptr;
};

} // namespace gal::game
