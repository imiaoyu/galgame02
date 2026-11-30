#pragma once

// ---------------------------------------------------------------------------
// IR 版本迁移器：把旧版本工程数据升级到当前 IR 格式版本。
//
// 约定：
//   - 版本号来自工程 JSON 的 "version" 字符串（如 "0.1" / "1.0"），
//     取其主版本号做兼容性判断，次版本号留给小修订。
//   - 迁移只做「数据结构升级」，不触碰执行语义；失败时给出人可读原因。
//   - project_from_json 在解析完成后自动调用本模块，调用方无需手动迁移。
// ---------------------------------------------------------------------------

#include <string>

namespace gal::ir {

struct Project;

// 当前 IR 格式版本（主版本号）。示例工程为 "1.0"。
constexpr int kCurrentIrVersion = 1;

// 把工程从 from_version 逐级迁移到 kCurrentIrVersion。
// from_version 由 parse_version 从 JSON 的 version 字段得到。
// 返回 false 表示版本不兼容（未来版本、非法版本或缺少迁移路径），error 给出原因。
bool migrate_project(Project* project, int from_version, std::string* error);

// 从版本字符串解析主版本号："1.0"->1, "0.1"->0, 空串/无数字前缀->0。
// 只读取开头的连续十进制数字，后面的 ".1" 等次版本信息忽略。
int parse_version(const std::string& version_string);

} // namespace gal::ir
