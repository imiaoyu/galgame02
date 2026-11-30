#pragma once

// ---------------------------------------------------------------------------
// 工程静态校验（计划 B9「校验展示」的数据侧实现，纯逻辑、可单测）。
//
// 校验的是"能加载但跑起来会出问题"的工程：入口缺失、跳转指向不存在的节点、
// 引用了未注册 / 文件不存在的资源、对白为空、选项没有分支、节点不可达等。
// UI 层（校验面板 / 保存前提示）只负责展示这份报告，判定规则不重复实现。
// ---------------------------------------------------------------------------

#include "gal/ir/ir_document.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gal::ir {

enum class IssueSeverity { Error, Warning, Info };

struct ValidationIssue {
    IssueSeverity severity = IssueSeverity::Error;
    std::string scene_id;
    std::string scene_title;
    std::string node_id;
    std::string node_title;
    std::string message;
};

struct ValidationReport {
    std::vector<ValidationIssue> issues;
    std::size_t errors = 0;
    std::size_t warnings = 0;
    std::size_t infos = 0;

    // 只有错误会阻止"可发布"；警告不阻止。
    bool ok() const { return errors == 0; }
    bool empty() const { return issues.empty(); }

    void add(IssueSeverity severity, const Scene* scene, const Node* node, std::string message);
};

struct ValidationOptions {
    // 资源根目录，与 ResourceManager 的默认值一致。
    std::string asset_root = "assets/";
    // 关掉可让纯内存测试（无 assets 目录）只校验结构。
    bool check_resource_files = true;
};

const char* severity_label(IssueSeverity severity);

// 工程级校验。报告顺序稳定：工程级 -> 资源级 -> 按场景/节点顺序。
ValidationReport validate_project(const Project& project, const ValidationOptions& options = {});

// 单个资源 id 是否可用：已注册（或本身就是路径）且文件存在。
bool resource_available(const Project& project, const std::string& resource_id,
                        const std::string& asset_root);

// 由入口节点出发可达的节点下标集合（与 validate_project 内判定一致，单测可直接用）。
std::vector<bool> reachable_nodes(const Scene& scene);

} // namespace gal::ir
