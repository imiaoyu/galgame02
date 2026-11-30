#include "gal/game/story_runner.h"

#include "gal/editor/ui/expression.h"
#include "gal/game/gallery_store.h"
#include "gal/util/string_util.h"

#include <cctype>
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

struct OperatorMatch {
    std::size_t pos = std::string::npos;
    std::string text;
};

// 从左到右扫描，双字符比较符优先，避免把 ">=" 误判成 ">"。
OperatorMatch find_operator(const std::string& expression) {
    for (std::size_t i = 0; i < expression.size(); ++i) {
        const char c = expression[i];
        if (c != '>' && c != '<' && c != '!' && c != '=') continue;
        if (i + 1 < expression.size()) {
            const std::string two = expression.substr(i, 2);
            if (two == ">=" || two == "<=" || two == "!=" || two == "==") {
                return OperatorMatch{i, two};
            }
        }
        if (c == '>' || c == '<') return OperatorMatch{i, std::string(1, c)};
    }
    return OperatorMatch{};
}

} // namespace

StoryRunner::StoryRunner(const ir::Project& project) : project_(project) {}

bool StoryRunner::start() {
    variables_ = project_.initial_variables;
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
    if (!locate_node(scene->entry_node)) return false;

    run_until_stop();
    return true;
}

const StageState& StoryRunner::state() const {
    return state_;
}

const std::map<std::string, std::string>& StoryRunner::variables() const {
    return variables_;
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
    state_ = StageState{};
    audio_commands_.clear();
    backlog_.clear();
    current_node_ = nullptr;
    missing_node_ = ir::Node{};
    scene_id_ = scene_id;

    const ir::Scene* scene = project_.find_scene(scene_id_);
    if (scene == nullptr) {
        mark_missing(node_id);
        return false;
    }
    const ir::Node* node = scene->find_node(node_id);
    if (node == nullptr) {
        mark_missing(node_id);
        return false;
    }

    node_id_ = node_id;
    action_index_ = action_index < node->actions.size() ? action_index : node->actions.size();
    current_node_ = node;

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

bool StoryRunner::jump_to(const std::string& target_node) {
    state_.pending_choices.clear();
    state_.waiting_for_advance = false;
    state_.text.clear();
    state_.speaker.clear();
    return locate_node(target_node);
}

bool StoryRunner::locate_node(const std::string& node_id) {
    const ir::Scene* scene = project_.find_scene(scene_id_);
    if (scene == nullptr) {
        mark_missing(node_id);
        return false;
    }
    const ir::Node* node = scene->find_node(node_id);
    if (node == nullptr) {
        mark_missing(node_id);
        return false;
    }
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
    *out = true; // 与 SimpleEvaluator 一致：求值失败时取保守值

    const std::string text = trim(expression);
    if (text.empty() || text == "true") return true;
    if (text == "false") {
        *out = false;
        return true;
    }

    // 变量按字符串形态推断类型后注入共享作用域。
    expr::ExpressionScope scope;
    for (const auto& entry : variables_) {
        const std::string& value = entry.second;
        if (value == "true") {
            scope.set_bool(entry.first, true);
        } else if (value == "false") {
            scope.set_bool(entry.first, false);
        } else {
            double number = 0.0;
            if (parse_number(value, &number)) {
                scope.set_number(entry.first, number);
            } else {
                scope.set_string(entry.first, value);
            }
        }
    }
    expr::SimpleEvaluator simple;

    const OperatorMatch op = find_operator(text);
    if (op.pos == std::string::npos) {
        // true/false、裸标识符真值判断：直接复用 SimpleEvaluator。
        if (!simple.evaluate(text, scope, out)) *out = true;
        return true;
    }

    const std::string left = trim(text.substr(0, op.pos));
    const std::string right = trim(text.substr(op.pos + op.text.size()));
    if (scope.get(left) == nullptr) return true; // 变量不存在：保守取真

    if (op.text == "==" || op.text == "!=") {
        // 相等/不等：复用 SimpleEvaluator（含带引号字符串、true/false、数字字面量）。
        const std::string probe = left + " " + op.text + " " + right;
        if (!simple.evaluate(probe, scope, out)) *out = true;
        return true;
    }

    // SimpleEvaluator 不支持 >= <= > <：这里做受限的安全比较。
    // 形态固定为「变量名 比较符 字面量」；两边能转成数字就按数字比，否则按字符串比。
    const auto var_it = variables_.find(left);
    if (var_it == variables_.end()) return true;
    const std::string lhs_text = trim(var_it->second);
    const std::string rhs_text = unquote(right);

    double lhs_number = 0.0;
    double rhs_number = 0.0;
    const bool numeric = parse_number(lhs_text, &lhs_number) && parse_number(rhs_text, &rhs_number);
    int cmp = 0;
    if (numeric) {
        cmp = (lhs_number > rhs_number) - (lhs_number < rhs_number);
    } else {
        const int raw = lhs_text.compare(rhs_text);
        cmp = (raw > 0) - (raw < 0);
    }

    if (op.text == ">=") *out = cmp >= 0;
    else if (op.text == "<=") *out = cmp <= 0;
    else if (op.text == ">") *out = cmp > 0;
    else if (op.text == "<") *out = cmp < 0;
    else *out = true;
    return true;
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
            // 到达显式 End:记录该节点为已达成结局(未注入画廊时无副作用)。
            if (gallery_ != nullptr) {
                gallery_->mark_ending(scene_id_, node_id_);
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
            const std::string value = unquote(action.variable_value);
            variables_[action.variable_name] = value;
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
