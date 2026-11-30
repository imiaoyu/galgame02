#pragma once

// ---------------------------------------------------------------------------
// 「把当前台面存进槽位 / 从槽位恢复到台面」的一步操作。
//
// 编辑器与播放器都要做这件事，差别只在状态栏文案。如果各自写一份，
// 早晚会出现「编辑器存了缩略图、播放器没存」这类漂移。
//
// 返回空串表示成功，否则是可展示给玩家的错误原因。
// header-only：只拼装已有接口，没有自己的状态，不值得单开一个编译单元。
// ---------------------------------------------------------------------------

#include "gal/game/save_system.h"
#include "gal/game/story_runner.h"
#include "gal/util/string_util.h"

#include <string>

namespace gal::game {

inline std::string save_runner_to_slot(SaveSystem& saves, int slot,
                                       const std::string& project_name,
                                       const StoryRunner& runner) {
    SaveSlot data = SaveSystem::capture(
        slot, project_name, gal::util::utf8_truncate(runner.state().text, 40), runner);
    // 舞台快照：只用于槽位列表的缩略图与说话人，读档时忽略。
    data.background_resource = runner.state().background_resource;
    data.speaker = runner.state().speaker;

    std::string error;
    if (!saves.save(data, &error)) return error.empty() ? "写入失败" : error;
    return {};
}

// project_name 非空时校验存档归属：存档目录是「相对当前工作目录」的 saves/，
// 换一个工程打开同一个 cwd 就会看到别人的槽位，直接读会落到不存在的节点上。
inline std::string load_runner_from_slot(SaveSystem& saves, int slot, StoryRunner& runner,
                                         const std::string& project_name = {}) {
    SaveSlot data;
    std::string error;
    if (!saves.load(slot, &data, &error)) return error.empty() ? "读取失败" : error;
    if (!project_name.empty() && !data.project_name.empty() && data.project_name != project_name) {
        return "该存档属于工程「" + data.project_name + "」，不是当前工程";
    }
    if (!runner.restore(data.scene_id, data.node_id, data.action_index, data.variables)) {
        return "存档指向的节点已不存在";
    }
    return {};
}

// 自动存档：只在「节点切换」时写一次（槽位 kAutoSaveSlot）。
//
// 为什么不每句都写：一句一写会在跳过已读时变成每帧一次磁盘写。
// 为什么不在切场景才写：一个场景里的选择支才是玩家最需要回退的地方。
// 节点粒度正好是「剧情结构上的一个岔口」，代价是每个节点一次写盘。
//
// last_node_id 由调用方持有，表示上次自动存档时的节点；首次调用传空串即可，
// 这样进入游戏后立刻就有自动存档可读。
// 返回 true 表示本次确实写了；错误不打断演出，通过 error 上抛给调用方决定怎么提示。
inline bool auto_save_on_node_change(SaveSystem& saves, const std::string& project_name,
                                     const StoryRunner& runner, std::string* last_node_id,
                                     std::string* error = nullptr) {
    if (last_node_id == nullptr) return false;
    if (error) error->clear();
    if (runner.state().finished) return false;

    const std::string& node = runner.node_id();
    if (*last_node_id == node) return false;
    *last_node_id = node;

    const std::string failure = save_runner_to_slot(saves, kAutoSaveSlot, project_name, runner);
    if (!failure.empty()) {
        if (error) *error = failure;
        return false;
    }
    return true;
}

} // namespace gal::game
