#include "gal/ir/validation.h"

#include "gal/ir/references.h"
#include "gal/util/path_util.h"

#include <algorithm>
#include <set>

namespace gal::ir {
namespace {

bool in_list(const std::string& value, const char* const* items, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        if (value == items[i]) return true;
    }
    return false;
}

} // namespace

void ValidationReport::add(IssueSeverity severity, const Scene* scene, const Node* node,
                           std::string message) {
    ValidationIssue issue;
    issue.severity = severity;
    if (scene != nullptr) {
        issue.scene_id = scene->id;
        issue.scene_title = scene->title;
    }
    if (node != nullptr) {
        issue.node_id = node->id;
        issue.node_title = node->title;
    }
    issue.message = std::move(message);
    issues.push_back(std::move(issue));

    switch (severity) {
        case IssueSeverity::Error: ++errors; break;
        case IssueSeverity::Warning: ++warnings; break;
        case IssueSeverity::Info: ++infos; break;
    }
}

const char* severity_label(IssueSeverity severity) {
    switch (severity) {
        case IssueSeverity::Error: return "错误";
        case IssueSeverity::Warning: return "警告";
        case IssueSeverity::Info: return "提示";
    }
    return "未知";
}

std::vector<bool> reachable_nodes(const Scene& scene) {
    std::vector<bool> reachable(scene.nodes.size(), false);
    if (scene.entry_node.empty()) return reachable;

    std::vector<std::string> pending{scene.entry_node};
    std::set<std::string> seen;
    while (!pending.empty()) {
        const std::string id = pending.back();
        pending.pop_back();
        if (!seen.insert(id).second) continue;

        for (std::size_t i = 0; i < scene.nodes.size(); ++i) {
            if (scene.nodes[i].id != id) continue;
            reachable[i] = true;
            for (const Action& action : scene.nodes[i].actions) {
                for_each_node_ref(action, [&](const std::string& target, NodeRefKind) {
                    if (!target.empty()) pending.push_back(target);
                });
            }
            break;
        }
    }
    return reachable;
}

bool resource_available(const Project& project, const std::string& resource_id,
                        const std::string& asset_root) {
    if (resource_id.empty()) return false;
    for (const Resource& resource : project.resources) {
        if (resource.id == resource_id) {
            return gal::util::file_exists_utf8(gal::util::join_path(asset_root, resource.path));
        }
    }
    // 未注册但直接写了路径：允许（运行时 ResourceManager 也会透传）。
    if (gal::util::looks_like_path(resource_id)) {
        return gal::util::file_exists_utf8(gal::util::join_path(asset_root, resource_id)) ||
               gal::util::file_exists_utf8(resource_id);
    }
    return false;
}

ValidationReport validate_project(const Project& project, const ValidationOptions& options) {
    ValidationReport report;

    if (project.scenes.empty()) {
        report.add(IssueSeverity::Error, nullptr, nullptr, "工程没有任何场景");
        return report;
    }

    // ---- 工程级 ----
    if (project.name.empty()) {
        report.add(IssueSeverity::Info, nullptr, nullptr, "工程没有名称");
    }
    std::set<std::string> scene_ids;
    for (const Scene& scene : project.scenes) {
        if (scene.id.empty()) {
            report.add(IssueSeverity::Error, &scene, nullptr, "场景缺少 id");
        } else if (!scene_ids.insert(scene.id).second) {
            report.add(IssueSeverity::Error, &scene, nullptr, "场景 id 重复：" + scene.id);
        }
        if (scene.title.empty()) {
            report.add(IssueSeverity::Info, &scene, nullptr, "场景没有标题");
        }
        if (scene.nodes.empty()) {
            report.add(IssueSeverity::Warning, &scene, nullptr, "场景没有任何节点");
        }
    }

    if (project.entry_scene.empty()) {
        report.add(IssueSeverity::Error, nullptr, nullptr, "未设置入口场景（entry_scene）");
    } else if (project.find_scene(project.entry_scene) == nullptr) {
        report.add(IssueSeverity::Error, nullptr, nullptr,
                   "入口场景不存在：" + project.entry_scene);
    }

    // ---- 资源表 ----
    std::set<std::string> resource_ids;
    for (const Resource& resource : project.resources) {
        if (resource.id.empty()) {
            report.add(IssueSeverity::Error, nullptr, nullptr,
                       "资源缺少 id（path=" + resource.path + "）");
            continue;
        }
        if (!resource_ids.insert(resource.id).second) {
            report.add(IssueSeverity::Error, nullptr, nullptr, "资源 id 重复：" + resource.id);
        }
        if (!resource.type.empty() && resource.type != "image" && resource.type != "audio") {
            report.add(IssueSeverity::Info, nullptr, nullptr,
                       "资源类型未知：" + resource.id + " -> " + resource.type);
        }
        if (resource.path.empty()) {
            report.add(IssueSeverity::Warning, nullptr, nullptr,
                       "资源没有路径：" + resource.id);
        } else if (options.check_resource_files) {
            const std::string full = gal::util::join_path(options.asset_root, resource.path);
            if (!gal::util::file_exists_utf8(full)) {
                report.add(IssueSeverity::Warning, nullptr, nullptr,
                           "资源文件缺失：" + resource.path);
            }
        }
    }

    // ---- 场景级 ----
    static const char* const kChannels[] = {"bgm", "sfx", "voice"};
    static const char* const kOps[] = {"play", "stop", "pause"};

    for (const Scene& scene : project.scenes) {
        if (scene.entry_node.empty()) {
            report.add(IssueSeverity::Error, &scene, nullptr, "场景未设置入口节点（entry_node）");
        } else if (scene.find_node(scene.entry_node) == nullptr) {
            report.add(IssueSeverity::Error, &scene, nullptr,
                       "入口节点不存在：" + scene.entry_node);
        }

        const std::vector<bool> reachable = reachable_nodes(scene);
        std::set<std::string> node_ids;

        for (std::size_t n = 0; n < scene.nodes.size(); ++n) {
            const Node& node = scene.nodes[n];
            if (node.id.empty()) {
                report.add(IssueSeverity::Error, &scene, &node, "节点缺少 id");
            } else if (!node_ids.insert(node.id).second) {
                report.add(IssueSeverity::Error, &scene, &node, "节点 id 重复：" + node.id);
            }
            if (node.actions.empty()) {
                report.add(IssueSeverity::Warning, &scene, &node, "节点没有任何指令");
            }
            if (n < reachable.size() && !reachable[n]) {
                report.add(IssueSeverity::Warning, &scene, &node,
                           "节点不可达：没有任何路径从入口连到这里");
            }

            for (std::size_t i = 0; i < node.actions.size(); ++i) {
                const Action& action = node.actions[i];
                const std::string where = "第 " + std::to_string(i + 1) + " 条 "
                    + std::string(action_type_name(action.type)) + "：";

                switch (action.type) {
                    case ActionType::Say:
                        if (action.text.empty()) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "对白内容为空");
                        }
                        if (action.speaker.empty()) {
                            report.add(IssueSeverity::Info, &scene, &node,
                                       where + "没有说话人（将显示为旁白）");
                        }
                        break;

                    case ActionType::Choice:
                        if (action.choices.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "选项没有任何分支");
                        }
                        for (std::size_t c = 0; c < action.choices.size(); ++c) {
                            const Choice& choice = action.choices[c];
                            const std::string tag = where + "选项 " + std::to_string(c + 1) + " ";
                            if (choice.text.empty()) {
                                report.add(IssueSeverity::Warning, &scene, &node,
                                           tag + "文本为空");
                            }
                            if (choice.target_node.empty()) {
                                report.add(IssueSeverity::Warning, &scene, &node,
                                           tag + "没有目标节点");
                            } else if (scene.find_node(choice.target_node) == nullptr) {
                                report.add(IssueSeverity::Error, &scene, &node,
                                           tag + "目标节点不存在：" + choice.target_node);
                            }
                        }
                        break;

                    case ActionType::Jump:
                        if (action.target_node.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "缺少目标节点");
                        } else if (scene.find_node(action.target_node) == nullptr) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "目标节点不存在：" + action.target_node);
                        }
                        break;

                    case ActionType::Condition:
                        if (action.expression.empty()) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "条件表达式为空");
                        }
                        if (action.true_node.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "缺少「真」分支目标");
                        } else if (scene.find_node(action.true_node) == nullptr) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "「真」分支节点不存在：" + action.true_node);
                        }
                        if (action.false_node.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "缺少「假」分支目标");
                        } else if (scene.find_node(action.false_node) == nullptr) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "「假」分支节点不存在：" + action.false_node);
                        }
                        break;

                    case ActionType::SetVariable:
                        if (action.variable_name.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "变量名为空");
                        }
                        break;

                    case ActionType::Background:
                        if (action.resource_id.empty()) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "没有指定背景资源");
                        }
                        break;

                    case ActionType::Sprite:
                        if (action.slot.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "没有指定立绘槽位（slot）");
                        }
                        break;

                    case ActionType::Audio:
                        if (!in_list(action.audio_channel, kChannels, 3)) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "音频通道未知：" + action.audio_channel);
                        }
                        if (!in_list(action.audio_op, kOps, 3)) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "音频操作未知：" + action.audio_op);
                        }
                        if (action.audio_op == "play" && action.resource_id.empty()) {
                            report.add(IssueSeverity::Error, &scene, &node,
                                       where + "播放操作没有资源");
                        }
                        break;

                    case ActionType::Wait:
                        if (action.duration_ms <= 0.0) {
                            report.add(IssueSeverity::Warning, &scene, &node,
                                       where + "等待时长不是正数");
                        }
                        break;

                    case ActionType::End:
                        break;
                }

                // 资源引用统一校验：图片/音频都走同一条规则。
                if (!action.resource_id.empty()
                    && (action.type == ActionType::Background
                        || action.type == ActionType::Sprite
                        || action.type == ActionType::Audio)) {
                    if (resource_ids.find(action.resource_id) == resource_ids.end()
                        && !gal::util::looks_like_path(action.resource_id)) {
                        report.add(IssueSeverity::Error, &scene, &node,
                                   where + "引用了未注册的资源：" + action.resource_id);
                    }
                }
            }

            // 节点尾部是否"收口"：没有跳转/分支/结束，运行时会停在节点末尾。
            if (!node.actions.empty()) {
                const ActionType last = node.actions.back().type;
                if (last != ActionType::Jump && last != ActionType::Condition
                    && last != ActionType::Choice && last != ActionType::End) {
                    report.add(IssueSeverity::Warning, &scene, &node,
                               "节点末尾没有跳转/分支/结束，运行到这里会停住");
                }
            }
        }
    }

    return report;
}

} // namespace gal::ir
