#include "gal/ir/migration.h"

#include "gal/ir/ir_document.h"

#include <string>

namespace gal::ir {

int parse_version(const std::string& version_string) {
    // 主版本号 = 字符串开头连续的十进制数字；空串或没有数字前缀按 0 处理。
    std::size_t i = 0;
    while (i < version_string.size()
           && version_string[i] >= '0' && version_string[i] <= '9') {
        ++i;
    }
    if (i == 0) return 0;

    int version = 0;
    for (std::size_t k = 0; k < i; ++k) {
        version = version * 10 + (version_string[k] - '0');
    }
    return version;
}

namespace {

// v0 -> v1 迁移钩子。
//
// 背景：v1 起 Action 增加了 fade_ms（立绘淡入淡出）字段。v0 工程的 Action
// 没有这个字段，而当前反序列化器对缺失字段已回退为默认值 0.0，
// 因此这里不需要改写任何值，只需把工程版本号推进到 v1。
//
// 后续若发生真正的结构变更（字段重命名、节点结构拆分等），
// 在下面这个遍历里逐 scene / node / action 补齐转换逻辑，例如：
//   for (auto& action : node.actions) { /* 旧字段 -> 新字段 */ }
// 多级迁移由 migrate_project 的 while 循环逐级调用本函数完成。
bool migrate_v0_to_v1(Project* project, std::string* error) {
    if (project == nullptr) {
        if (error) *error = "迁移目标工程为空";
        return false;
    }

    for (auto& scene : project->scenes) {
        for (auto& node : scene.nodes) {
            for (auto& action : node.actions) {
                // v0 无 fade_ms，反序列化已保持默认 0.0，无需处理。
                (void)action;
            }
        }
    }

    project->version = "1.0";
    return true;
}

} // namespace

bool migrate_project(Project* project, int from_version, std::string* error) {
    if (project == nullptr) {
        if (error) *error = "迁移目标工程为空";
        return false;
    }
    if (from_version > kCurrentIrVersion) {
        if (error) *error = "工程版本过新";
        return false;
    }
    if (from_version < 0) {
        if (error) *error = "非法工程版本: " + std::to_string(from_version);
        return false;
    }

    // 逐级迁移：v0 -> v1 -> ... -> kCurrentIrVersion。
    // 新增版本时在此 switch 增加 case 即可，旧版本自动走完整升级链。
    int version = from_version;
    while (version < kCurrentIrVersion) {
        switch (version) {
            case 0:
                if (!migrate_v0_to_v1(project, error)) return false;
                break;
            default:
                if (error) {
                    *error = "缺少从 v" + std::to_string(version) + " 的迁移路径";
                }
                return false;
        }
        ++version;
    }
    return true;
}

} // namespace gal::ir
