#include "gal/editor/core/scene_ops.h"

#include "gal/util/action_meta.h"

#include <algorithm>

namespace gal::editor::core {
namespace {

// 从 "node_07" 这类 id 里取出数字部分；不匹配返回 0。
int numeric_suffix(const std::string& id, const std::string& prefix) {
    if (id.size() <= prefix.size() || id.compare(0, prefix.size(), prefix) != 0) return 0;
    int value = 0;
    for (std::size_t i = prefix.size(); i < id.size(); ++i) {
        const char c = id[i];
        if (c < '0' || c > '9') return 0;
        value = value * 10 + (c - '0');
    }
    return value;
}

std::string format_suffix(int value) {
    const std::string digits = std::to_string(value);
    return digits.size() < 2 ? "0" + digits : digits;
}

} // namespace

ir::Scene* active_scene(ir::Project& project, const AppContext& context) {
    if (!context.active_scene.empty()) {
        if (ir::Scene* scene = project.find_scene(context.active_scene)) return scene;
    }
    if (ir::Scene* scene = project.find_scene(project.entry_scene)) return scene;
    if (!project.scenes.empty()) return &project.scenes.front();
    return nullptr;
}

const ir::Scene* active_scene(const ir::Project& project, const AppContext& context) {
    if (!context.active_scene.empty()) {
        if (const ir::Scene* scene = project.find_scene(context.active_scene)) return scene;
    }
    if (const ir::Scene* scene = project.find_scene(project.entry_scene)) return scene;
    if (!project.scenes.empty()) return &project.scenes.front();
    return nullptr;
}

void set_active_scene(ir::Project& project, AppContext& context, const std::string& scene_id) {
    if (project.find_scene(scene_id) == nullptr) return;
    context.active_scene = scene_id;
    context.selection.clear();

    // 切场景后默认选中入口节点，避免"换了场景但选中是空的"的空白状态。
    if (const ir::Scene* scene = project.find_scene(scene_id)) {
        for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
            if (scene->nodes[i].id == scene->entry_node) {
                context.selection.set_single(node_entity(i));
                break;
            }
        }
    }
}

ir::Node* selected_node(ir::Project& project, const AppContext& context) {
    ir::Scene* scene = active_scene(project, context);
    if (scene == nullptr || context.selection.empty()) return nullptr;
    std::size_t index = 0;
    if (!entity_to_node_index(context.selection.active(), &index)) return nullptr;
    if (index >= scene->nodes.size()) return nullptr;
    return &scene->nodes[index];
}

const ir::Node* selected_node(const ir::Project& project, const AppContext& context) {
    const ir::Scene* scene = active_scene(project, context);
    if (scene == nullptr || context.selection.empty()) return nullptr;
    std::size_t index = 0;
    if (!entity_to_node_index(context.selection.active(), &index)) return nullptr;
    if (index >= scene->nodes.size()) return nullptr;
    return &scene->nodes[index];
}

std::string selected_node_id(const ir::Project& project, const AppContext& context) {
    const ir::Node* node = selected_node(project, context);
    return node == nullptr ? std::string() : node->id;
}

bool select_node(ir::Project& project, AppContext& context,
                 const std::string& scene_id, const std::string& node_id) {
    ir::Scene* scene = project.find_scene(scene_id);
    if (scene == nullptr) return false;
    for (std::size_t i = 0; i < scene->nodes.size(); ++i) {
        if (scene->nodes[i].id != node_id) continue;
        context.active_scene = scene_id;
        context.selection.set_single(node_entity(i));
        return true;
    }
    return false;
}

std::string next_node_id(const ir::Scene& scene) {
    const std::string prefix = "node_";
    int max_num = 0;
    for (const ir::Node& node : scene.nodes) {
        max_num = std::max(max_num, numeric_suffix(node.id, prefix));
    }
    for (int candidate = max_num + 1;; ++candidate) {
        std::string id = prefix + format_suffix(candidate);
        if (scene.find_node(id) == nullptr) return id;
    }
}

std::string next_scene_id(const ir::Project& project) {
    const std::string prefix = "scene_";
    int max_num = 0;
    for (const ir::Scene& scene : project.scenes) {
        max_num = std::max(max_num, numeric_suffix(scene.id, prefix));
    }
    for (int candidate = max_num + 1;; ++candidate) {
        std::string id = prefix + format_suffix(candidate);
        if (project.find_scene(id) == nullptr) return id;
    }
}

ir::Node make_node(ir::ActionType type, const ir::Scene& scene, float editor_x, float editor_y) {    ir::Node node;
    node.id = next_node_id(scene);
    node.editor_x = editor_x;
    node.editor_y = editor_y;

    ir::Action action;
    action.type = type;
    switch (type) {
        case ir::ActionType::Say:
            action.speaker = "樱";
            action.text = "在此输入对白";
            break;
        case ir::ActionType::Choice:
            action.choices = {{"选项一", ""}, {"选项二", ""}};
            break;
        case ir::ActionType::Jump:
            // 目标留空：让用户从下拉里选，强行指一个节点反而更容易出错。
            break;
        case ir::ActionType::SetVariable:
            action.variable_name = "affection";
            action.variable_value = "0";
            break;
        case ir::ActionType::Condition:
            action.expression = "affection >= 1";
            break;
        case ir::ActionType::Background:
            break;
        case ir::ActionType::Sprite:
            action.slot = "right";
            break;
        case ir::ActionType::Audio:
            action.audio_channel = "bgm";
            action.audio_op = "play";
            break;
        case ir::ActionType::Wait:
            action.duration_ms = 800.0;
            break;
        case ir::ActionType::End:
            break;
    }

    node.title = std::string("新") + ir::action_meta(type).label_zh + "节点";
    node.actions.push_back(std::move(action));
    return node;
}

std::size_t action_append_position(const ir::Node& node) {
    std::size_t pos = node.actions.size();
    while (pos > 0) {
        const ir::ActionType type = node.actions[pos - 1].type;
        if (type != ir::ActionType::End && type != ir::ActionType::Jump
            && type != ir::ActionType::Choice && type != ir::ActionType::Condition) {
            break;
        }
        --pos;
    }
    return pos;
}

// ---- 剧本快速录入：解析 `角色：台词` 文本 ----
std::vector<ParsedLine> parse_script_lines(const std::string& script) {
    std::vector<ParsedLine> out;
    // 按行切分：兼容 \n 与 \r\n（作者可能从别处复制带 \r 的文本）。
    std::size_t start = 0;
    while (start <= script.size()) {
        std::size_t end = script.find('\n', start);
        if (end == std::string::npos) end = script.size();
        std::string line = script.substr(start, end - start);
        start = end + 1;

        // 去掉首尾空白（含 \r）。空行跳过。
        const auto first = line.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) continue;
        const auto last = line.find_last_not_of(" \t\r\n");
        line = line.substr(first, last - first + 1);

        // 注释行跳过。
        if (line[0] == '#') continue;

        // 找说话人分隔符：中英文冒号都认，取先出现者（按字节位置比较，UTF-8 中文冒号占 3 字节）。
        const std::size_t cn = line.find("\xef\xbc\x9a"); // U+FF1A ：（UTF-8）
        const std::size_t en = line.find(':');
        std::size_t sep = std::string::npos;
        if (cn != std::string::npos && en != std::string::npos) {
            sep = std::min(cn, en);
        } else {
            sep = (cn != std::string::npos) ? cn : en;
        }

        ParsedLine parsed;
        if (sep == std::string::npos) {
            // 无冒号：整行当旁白（speaker 空），仍生成一条 Say。
            parsed.text = line;
        } else {
            parsed.speaker = line.substr(0, sep);
            // 去掉说话人尾随空白。
            const auto sp_last = parsed.speaker.find_last_not_of(" \t");
            if (sp_last == std::string::npos) {
                parsed.speaker.clear();
            } else {
                parsed.speaker = parsed.speaker.substr(0, sp_last + 1);
            }
            // 台词从分隔符之后开始。中文冒号是 3 字节 UTF-8，英文冒号 1 字节，
            // 按实际宽度跳过——否则 substr(sep+1) 会把中文冒号的残余字节带进台词。
            const std::size_t sep_width = (sep == cn) ? 3 : 1;
            std::string text = line.substr(sep + sep_width);
            const auto t_first = text.find_first_not_of(" \t");
            if (t_first == std::string::npos) {
                text.clear();
            } else {
                text = text.substr(t_first);
            }
            parsed.text = text;
        }

        // 台词为空（只有说话人没内容）时跳过：空 Say 节点没有意义。
        if (parsed.text.empty()) continue;
        out.push_back(std::move(parsed));

        if (start > script.size()) break;
    }
    return out;
}

} // namespace gal::editor::core
