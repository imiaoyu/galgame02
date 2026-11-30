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

} // namespace gal::editor::core
