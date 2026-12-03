#include "gal/game/story_runner.h"

#include "gal/editor/ui/expression.h"
#include "gal/game/gallery_store.h"
#include "gal/util/string_util.h"

#include <cctype>
#include <cstring>
#include <string_view>
#include <utility>

namespace gal::game {

// trim / parse_number / unquote 统一使用公共实现，消除本文件的重复造轮子。
using gal::util::parse_number;
using gal::util::trim;
using gal::util::unquote;

namespace {

namespace expr = gal::editor::ui;

constexpr int kMaxStepsPerRun = 1000;

std::string to_lower_ascii(std::string text) {
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

// 判断表达式是否为「裸标识符」（无运算符、无括号的单一变量名）。
// 用于 Condition 容错：作者引用了一个不存在的变量时保守取真，而不是当 false 静默失效。
bool is_bare_identifier(const std::string& text) {
    if (text.empty()) return false;
    if (!std::isalpha(static_cast<unsigned char>(text[0])) && text[0] != '_') return false;
    for (char c : text) {
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '_') return false;
    }
    return true;
}

} // namespace

StoryRunner::StoryRunner(const ir::Project& project) : project_(project) {}

bool StoryRunner::start() {
    variables_ = project_.initial_variables;
    temp_variables_.clear(); // A-05：新一次运行，临时变量清空
    call_stack_.clear();     // A-04：清空调用栈
    state_ = StageState{};
    audio_commands_.clear();
    backlog_.clear();
    current_node_ = nullptr;
    missing_node_ = ir::Node{};
    scene_id_ = project_.entry_scene;

    const ir::Scene* scene = project_.find_scene(scene_id_);
    if (scene == nullptr) {
        mark_missing("");
        return false;
    }
    if (!locate_node(scene_id_, scene->entry_node)) return false;

    run_until_stop();
    return true;
}

const StageState& StoryRunner::state() const {
    return state_;
}

const std::map<std::string, std::string>& StoryRunner::variables() const {
    return variables_;
}

const std::map<std::string, std::string>& StoryRunner::temp_variables() const {
    return temp_variables_;
}

const std::string* StoryRunner::resolve_variable(const std::string& name) const {
    // temp 优先于 global：同名时临时变量遮蔽全局。
    const auto temp = temp_variables_.find(name);
    if (temp != temp_variables_.end()) return &temp->second;
    const auto global = variables_.find(name);
    if (global != variables_.end()) return &global->second;
    return nullptr;
}

void StoryRunner::set_variable(const std::string& name, const std::string& value) {
    if (name.rfind(kTempPrefix, 0) == 0) {
        temp_variables_[name] = value; // temp_ 前缀：本次运行有效，不进存档
    } else {
        variables_[name] = value;      // 其余：global，进存档
    }
}

void StoryRunner::advance() {
    if (state_.finished) return;
    if (!state_.pending_choices.empty()) return; // Choice 必须走 choose()

    if (state_.waiting_for_advance || state_.wait_remaining_ms > 0.0) {
        state_.waiting_for_advance = false;
        state_.wait_remaining_ms = 0.0;
        state_.text.clear();
        state_.speaker.clear();
        if (current_node_ != nullptr && action_index_ < current_node_->actions.size()) {
            ++action_index_;
        }
    }
    run_until_stop();
}

bool StoryRunner::tick_wait(double dt_ms) {
    if (state_.wait_remaining_ms <= 0.0) return false;
    state_.wait_remaining_ms -= dt_ms;
    if (state_.wait_remaining_ms <= 0.0) {
        state_.wait_remaining_ms = 0.0;
        advance();
        return false; // 等待已结束
    }
    return true; // 仍在等待
}

bool StoryRunner::choose(std::size_t index) {
    if (state_.finished) return false;
    if (index >= state_.pending_choices.size()) return false;
    const std::string target = state_.pending_choices[index].target_node;
    if (!jump_to(target)) return false;
    run_until_stop();
    return true;
}

bool StoryRunner::restore(const std::string& scene_id, const std::string& node_id,
                          std::size_t action_index,
                          const std::map<std::string, std::string>& variables) {
    variables_ = variables;
    temp_variables_.clear(); // A-05：读档恢复的是 global，临时变量清空
    call_stack_.clear();     // A-04：读档恢复到具体节点，调用栈不持久化，清空
    state_ = StageState{};
    audio_commands_.clear();
    backlog_.clear();
    current_node_ = nullptr;
    missing_node_ = ir::Node{};
    scene_id_ = scene_id;

    if (!locate_node(scene_id, node_id)) return false;

    action_index_ = action_index < current_node_->actions.size()
                        ? action_index
                        : current_node_->actions.size();

    run_until_stop();
    return true;
}

std::string StoryRunner::scene_id() const {
    return scene_id_;
}

std::string StoryRunner::node_id() const {
    return node_id_;
}

std::size_t StoryRunner::action_index() const {
    return action_index_;
}

std::string StoryRunner::node_title() const {
    return current_node_ == nullptr ? std::string() : current_node_->title;
}

std::vector<AudioCommand> StoryRunner::drain_audio_commands() {
    std::vector<AudioCommand> result;
    result.swap(audio_commands_);
    return result;
}

const std::vector<BacklogEntry>& StoryRunner::backlog() const {
    return backlog_;
}

void StoryRunner::clear_backlog() {
    backlog_.clear();
}

void StoryRunner::push_backlog(const std::string& speaker, const std::string& text) {
    if (text.empty()) return;
    // 不做「同句去重」：Condition 跳回同一节点属于真实重复播放，
    // 回看里应出现两条，吞掉反而会让玩家对不上剧情。
    backlog_.push_back(BacklogEntry{speaker, text});
    if (backlog_.size() > kMaxBacklog) {
        backlog_.erase(backlog_.begin(),
                       backlog_.begin() + static_cast<std::ptrdiff_t>(backlog_.size() - kMaxBacklog));
    }
}

// 跳转：target 可以是
//   - 普通节点 id：当前场景内跳转。
//   - "scene://<场景id>/<节点id>"：跨场景跳转（子图调用）。压入返回栈，场景内的 End
//     弹栈 Return 回到调用点；栈空时 End 才是真正结束。
bool StoryRunner::jump_to(const std::string& target) {
    state_.pending_choices.clear();
    state_.waiting_for_advance = false;
    state_.text.clear();
    state_.speaker.clear();

    std::string target_scene, target_node;
    if (parse_scene_target(target, &target_scene, &target_node)) {
        // 跨场景 Call：记下返回点（当前场景/节点/指令下标），供 End 弹栈 Return。
        CallFrame frame;
        frame.scene_id = scene_id_;
        frame.node_id = node_id_;
        frame.action_index = action_index_ + 1; // 返回到触发跳转那条指令的下一条
        call_stack_.push_back(std::move(frame));
        return locate_node(target_scene, target_node);
    }

    return locate_node(scene_id_, target);
}

bool StoryRunner::locate_node(const std::string& scene_id, const std::string& node_id) {
    const ir::Scene* scene = project_.find_scene(scene_id);
    if (scene == nullptr) {
        mark_missing(node_id);
        return false;
    }
    const ir::Node* node = scene->find_node(node_id);
    if (node == nullptr) {
        mark_missing(node_id);
        return false;
    }
    scene_id_ = scene_id;
    node_id_ = node_id;
    action_index_ = 0;
    current_node_ = node;
    return true;
}

void StoryRunner::mark_missing(const std::string& node_id) {
    missing_node_ = ir::Node{};
    missing_node_.id = node_id;
    missing_node_.title = "缺失节点";
    current_node_ = &missing_node_;
    node_id_ = node_id;
    action_index_ = 0;
    state_.finished = true;
    state_.pending_choices.clear();
    state_.waiting_for_advance = false;
    state_.speaker.clear();
    state_.text.clear();
}

bool StoryRunner::evaluate_condition(const std::string& expression, bool* out) const {
    if (out == nullptr) return false;
    *out = true; // 求值失败时取保守值（与旧口径一致）

    const std::string text = trim(expression);
    if (text.empty() || text == "true") return true;
    if (text == "false") {
        *out = false;
        return true;
    }

    // 变量按字符串形态推断类型后注入共享作用域（global + temp_，temp 优先）。
    expr::ExpressionScope scope;
    build_expression_scope(&scope);
    expr::SimpleEvaluator simple;

    // 容错保真：表达式引用的主变量若不存在，保守取真（作者拼错变量名时分支不静默失效）。
    // 用 resolve_variable 同时覆盖 global 与 temp_。
    {
        const bool bare_missing = is_bare_identifier(text) && resolve_variable(text) == nullptr;
        if (bare_missing) return true; // 裸变量不存在：保守取真
    }

    // 统一走 A-03 完整求值器（算术/布尔/括号/比较/内置函数），替换旧的两套不完整实现。
    if (!simple.evaluate(text, scope, out)) *out = true;
    return true;
}

void StoryRunner::build_expression_scope(expr::ExpressionScope* scope) const {
    if (scope == nullptr) return;
    // 先注入 global，再注入 temp_（同名时后者覆盖前者，实现 temp 优先遮蔽）。
    for (const auto& entry : variables_) {
        inject_variable(entry.first, entry.second, scope);
    }
    for (const auto& entry : temp_variables_) {
        inject_variable(entry.first, entry.second, scope);
    }
}

void StoryRunner::inject_variable(const std::string& name, const std::string& value,
                                  expr::ExpressionScope* scope) {
    if (scope == nullptr) return;
    // 变量在 IR 里统一按字符串存储，这里按字面形态推断类型：
    // "true"/"false" -> bool，可解析成数字 -> number，其余 -> string。
    if (value == "true") {
        scope->set_bool(name, true);
    } else if (value == "false") {
        scope->set_bool(name, false);
    } else {
        double number = 0.0;
        if (parse_number(value, &number)) {
            scope->set_number(name, number);
        } else {
            scope->set_string(name, value);
        }
    }
}

bool StoryRunner::parse_scene_target(const std::string& target, std::string* scene_id,
                                     std::string* node_id) {
    if (scene_id == nullptr || node_id == nullptr) return false;
    // 形态："scene://<场景id>/<节点id>"。非此形态（普通节点 id）返回 false。
    constexpr const char* kScheme = "scene://";
    const std::size_t scheme_len = std::strlen(kScheme);
    if (target.rfind(kScheme, 0) != 0) return false;
    const std::string rest = target.substr(scheme_len);
    const std::size_t slash = rest.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= rest.size()) return false;
    *scene_id = rest.substr(0, slash);
    *node_id = rest.substr(slash + 1);
    return !scene_id->empty() && !node_id->empty();
}

void StoryRunner::run_until_stop() {
    for (int steps = 0; steps < kMaxStepsPerRun; ++steps) {
        if (state_.finished) return;
        if (current_node_ == nullptr) {
            mark_missing(node_id_);
            return;
        }
        if (action_index_ >= current_node_->actions.size()) {
            // 节点指令耗尽且没有显式 End：视为剧情结束。
            state_.finished = true;
            state_.pending_choices.clear();
            state_.waiting_for_advance = false;
            state_.speaker.clear();
            state_.text.clear();
            return;
        }

        const ir::Action& action = current_node_->actions[action_index_];
        switch (action.type) {
        case ir::ActionType::Say:
            state_.speaker = action.speaker;
            state_.text = action.text;
            push_backlog(action.speaker, action.text);
            state_.waiting_for_advance = true;
            state_.pending_choices.clear();
            ++state_.line_serial; // 唯一标识本句，渲染层据此重置逐字机（连续相同文本也会区分）
            return; // 停在 Say；action_index_ 保持指向本条，由 advance() 越过

        case ir::ActionType::Choice:
            state_.pending_choices = action.choices;
            state_.waiting_for_advance = false;
            state_.speaker.clear();
            state_.text.clear();
            return; // 停在 Choice，等待 choose()

        case ir::ActionType::End:
            // 到达显式 End:先记录该节点为已达成结局(未注入画廊时无副作用)。
            if (gallery_ != nullptr) {
                gallery_->mark_ending(scene_id_, node_id_);
            }
            // A-04 子图 Return：若处于跨场景 Call 之中，弹栈回到调用点继续，
            // 而不是结束整段剧情。栈空才是真正的剧情结束。
            if (!call_stack_.empty()) {
                const CallFrame frame = call_stack_.back();
                call_stack_.pop_back();
                if (locate_node(frame.scene_id, frame.node_id)) {
                    action_index_ = frame.action_index;
                    run_until_stop();
                    return;
                }
                // 返回点失效（调用方场景/节点被删）：退化为结束。
            }
            state_.finished = true;
            state_.pending_choices.clear();
            state_.waiting_for_advance = false;
            state_.speaker.clear();
            state_.text.clear();
            return;

        case ir::ActionType::Jump:
            jump_to(action.target_node);
            break;

        case ir::ActionType::Condition: {
            bool branch = true;
            evaluate_condition(action.expression, &branch);
            jump_to(branch ? action.true_node : action.false_node);
            break;
        }

        case ir::ActionType::SetVariable: {
            // A-05 变量作用域：temp_ 前缀进临时表（不进存档），其余进 global。
            const std::string value = unquote(action.variable_value);
            set_variable(action.variable_name, value);
            ++action_index_;
            break;
        }

        case ir::ActionType::Background:
            state_.background_resource = action.resource_id;
            // 背景图是最常见的 CG/场景图:切到即解锁(未注入画廊时无副作用)。
            if (gallery_ != nullptr) {
                gallery_->unlock_cg(action.resource_id);
            }
            ++action_index_;
            break;

        case ir::ActionType::Sprite:
            state_.sprites[action.slot] = action.resource_id;
            state_.sprite_fade_ms[action.slot] = action.fade_ms;
            ++action_index_;
            break;

        case ir::ActionType::Audio: {
            AudioCommand command;
            const std::string op = to_lower_ascii(action.audio_op);
            if (op == "stop") command.op = AudioCommand::Op::Stop;
            else if (op == "pause") command.op = AudioCommand::Op::Pause;
            else command.op = AudioCommand::Op::Play;
            command.channel = action.audio_channel;
            command.resource_id = action.resource_id;
            audio_commands_.push_back(std::move(command));
            ++action_index_;
            break;
        }

        case ir::ActionType::Wait:
            // 停在 Wait，由上层 update 递减 wait_remaining_ms，到 0 后调 advance 越过。
            state_.wait_remaining_ms = action.duration_ms;
            return;

        default:
            ++action_index_;
            break;
        }
    }

    // 单轮执行超过上限：判定为死循环，强制收束。
    state_.finished = true;
    state_.pending_choices.clear();
    state_.waiting_for_advance = false;
}

} // namespace gal::game
