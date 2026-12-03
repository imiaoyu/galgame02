#include "gal/game/save_system.h"

#include "gal/core/json.h"
#include "gal/util/path_util.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>
#include <utility>

namespace gal::game {
namespace {

using gal::core::Json;

constexpr const char* kFormat = "galgame-save";

// 存档 JSON 的当前版本（落在 save_system.h），这里只断言它合法。
static_assert(kSaveFormatVersion >= 1, "存档版本号必须从 1 开始");

std::string slot_path(const std::string& directory, int slot_id) {
    return directory + "/slot_" + std::to_string(slot_id) + ".json";
}

void set_error(std::string* error, const std::string& message) {
    if (error) *error = message;
}

// 本地时间 "YYYY-MM-DD HH:MM:SS"
std::string now_string() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    std::tm timeinfo{};
#ifdef _WIN32
    localtime_s(&timeinfo, &t);
#else
    localtime_r(&t, &timeinfo);
#endif
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%04d-%02d-%02d %02d:%02d:%02d",
                  timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
                  timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    return std::string(buffer);
}

bool get_string(const Json& root, const char* key, std::string* out, std::string* error) {
    const Json* value = root.find(key);
    if (value == nullptr || value->type != Json::Type::String) {
        set_error(error, std::string("存档缺少或字段类型错误: ") + key);
        return false;
    }
    *out = value->as_string();
    return true;
}

bool get_number(const Json& root, const char* key, double* out, std::string* error) {
    const Json* value = root.find(key);
    if (value == nullptr || value->type != Json::Type::Number) {
        set_error(error, std::string("存档缺少或字段类型错误: ") + key);
        return false;
    }
    *out = value->as_number();
    return true;
}

} // namespace

SaveSystem::SaveSystem(std::string directory) : directory_(std::move(directory)) {}

bool SaveSystem::save(const SaveSlot& slot, std::string* error) const {
    std::error_code ec;
    std::filesystem::create_directories(directory_, ec);
    if (ec) {
        set_error(error, "无法创建存档目录: " + directory_ + " (" + ec.message() + ")");
        return false;
    }

    Json root = Json::object();
    root.set("format", Json::string(kFormat));
    root.set("version", Json::from_number(kSaveFormatVersion));
    root.set("slot", Json::from_number(static_cast<double>(slot.slot)));
    root.set("project_name", Json::string(slot.project_name));
    root.set("scene_id", Json::string(slot.scene_id));
    root.set("node_id", Json::string(slot.node_id));
    root.set("action_index", Json::from_number(static_cast<double>(slot.action_index)));

    Json variables = Json::object();
    for (const auto& kv : slot.variables) {
        variables.set(kv.first, Json::string(kv.second));
    }
    root.set("variables", std::move(variables));

    root.set("saved_at", Json::string(now_string()));
    root.set("preview_text", Json::string(slot.preview_text));
    root.set("background_resource", Json::string(slot.background_resource));
    root.set("speaker", Json::string(slot.speaker));

    const std::string path = slot_path(directory_, slot.slot);
    const std::string text = gal::core::json_dump(root);
    // 中文路径：走 write_file_utf8（Windows 用 CreateFileW 宽字符），窄字符 ofstream 按 ACP 解释会失败。
    std::vector<unsigned char> bytes(text.begin(), text.end());
    if (!gal::util::write_file_utf8(path, bytes)) {
        set_error(error, "无法写入存档文件: " + path);
        return false;
    }
    return true;
}

bool SaveSystem::load(int slot_id, SaveSlot* out, std::string* error) const {
    if (out == nullptr) {
        set_error(error, "读档失败: 输出指针为空");
        return false;
    }

    const std::string path = slot_path(directory_, slot_id);
    std::error_code ec;
    const bool present = std::filesystem::exists(path, ec);
    if (ec) {
        set_error(error, "无法访问存档文件: " + path + " (" + ec.message() + ")");
        return false;
    }
    if (!present) {
        set_error(error, "存档文件不存在: " + path);
        return false;
    }

    // 中文路径：走 read_file_bytes_wide（Windows 用 CreateFileW 宽字符），窄字符 ifstream 按 ACP 解释会失败。
    std::vector<unsigned char> bytes;
    if (!gal::util::read_file_bytes_wide(path, &bytes)) {
        set_error(error, "无法读取存档文件: " + path);
        return false;
    }
    const std::string text(bytes.begin(), bytes.end());

    Json root;
    if (!gal::core::JsonParser::parse(text, &root, error)) {
        if (error) {
            *error = "存档 JSON 解析失败: " + *error;
        } else {
            set_error(error, "存档 JSON 解析失败");
        }
        return false;
    }
    if (root.type != Json::Type::Object) {
        set_error(error, "存档根节点必须是对象: " + path);
        return false;
    }

    std::string format;
    if (!get_string(root, "format", &format, error)) return false;
    if (format != kFormat) {
        set_error(error, std::string("存档格式不匹配: 期望 ") + kFormat + "，实际 " + format);
        return false;
    }

    double version = 0.0;
    if (!get_number(root, "version", &version, error)) return false;
    const int from_version = static_cast<int>(version);
    if (from_version > kSaveFormatVersion) {
        set_error(error, "存档版本过新（本程序支持到 v" +
                             std::to_string(kSaveFormatVersion) + "，存档是 v" +
                             std::to_string(from_version) + "），请升级程序");
        return false;
    }

    // 版本链迁移：旧档沿 v1->v2->... 逐级升到当前版本。任一级失败只影响这一档，
    // 由调用方（list / overlay）把它标成"损坏/不可用"，不会拖垮其它槽位或程序。
    if (!migrate_save_json(root, from_version, error)) return false;

    SaveSlot slot;
    double slot_value = 0.0;
    if (!get_number(root, "slot", &slot_value, error)) return false;
    slot.slot = static_cast<int>(slot_value);
    if (!get_string(root, "project_name", &slot.project_name, error)) return false;
    if (!get_string(root, "scene_id", &slot.scene_id, error)) return false;
    if (!get_string(root, "node_id", &slot.node_id, error)) return false;

    double action_index = 0.0;
    if (!get_number(root, "action_index", &action_index, error)) return false;
    if (action_index < 0.0) {
        set_error(error, "存档剧情位置非法: action_index 为负数");
        return false;
    }
    slot.action_index = static_cast<std::size_t>(action_index);

    const Json* variables = root.find("variables");
    if (variables == nullptr || variables->type != Json::Type::Object) {
        set_error(error, "存档缺少或字段类型错误: variables");
        return false;
    }
    for (const auto& kv : variables->members) {
        slot.variables[kv.first] = kv.second.as_string();
    }

    if (!get_string(root, "saved_at", &slot.saved_at, error)) return false;
    if (!get_string(root, "preview_text", &slot.preview_text, error)) return false;

    // 缩略图字段是后加的：旧存档没有这两个键也必须能读出来，因此按可选处理。
    const Json* background = root.find("background_resource");
    if (background != nullptr && background->type == Json::Type::String) {
        slot.background_resource = background->text;
    }
    const Json* speaker = root.find("speaker");
    if (speaker != nullptr && speaker->type == Json::Type::String) {
        slot.speaker = speaker->text;
    }

    // 元数据完整性校验：迁移只保证"结构升级到位"，是否齐全合法在这里把关。
    if (!validate_save_slot(slot, error)) return false;

    *out = std::move(slot);
    return true;
}

std::vector<SaveSlot> SaveSystem::list(std::string* error) const {
    if (error) error->clear();

    std::vector<CorruptSlot> corrupt;
    std::vector<SaveSlot> slots;
    list_detailed(&slots, &corrupt);
    // 把跳过的损坏槽位汇总进 error（不影响返回的有效档）。
    for (const CorruptSlot& c : corrupt) {
        if (error) {
            if (!error->empty()) *error += "; ";
            *error += "槽位 " + std::to_string(c.slot) + " 已跳过: " + c.reason;
        }
    }
    return slots;
}

void SaveSystem::list_detailed(std::vector<SaveSlot>* valid_slots,
                               std::vector<CorruptSlot>* corrupt) const {
    if (valid_slots != nullptr) valid_slots->clear();
    if (corrupt != nullptr) corrupt->clear();

    for (int id = kAutoSaveSlot; id <= kManualSlotCount; ++id) {
        if (!exists(id)) continue;

        SaveSlot slot;
        std::string slot_error;
        if (!load(id, &slot, &slot_error)) {
            // 单个损坏槽位绝不让整个存档列表失效，也不让程序崩：
            // 记下原因交给 UI 标「损坏/不可用」，其它槽位照常。
            if (corrupt != nullptr) {
                CorruptSlot bad;
                bad.slot = id;
                bad.reason = slot_error.empty() ? "存档损坏，原因未知" : slot_error;
                corrupt->push_back(std::move(bad));
            }
            continue;
        }
        if (valid_slots != nullptr) valid_slots->push_back(std::move(slot));
    }
}

bool SaveSystem::remove(int slot_id, std::string* error) const {
    const std::string path = slot_path(directory_, slot_id);
    std::error_code ec;
    const bool present = std::filesystem::exists(path, ec);
    if (ec) {
        set_error(error, "无法访问存档文件: " + path + " (" + ec.message() + ")");
        return false;
    }
    if (!present) {
        set_error(error, "存档文件不存在: " + path);
        return false;
    }

    std::filesystem::remove(path, ec);
    if (ec) {
        set_error(error, "删除存档失败: " + path + " (" + ec.message() + ")");
        return false;
    }
    return true;
}

bool SaveSystem::exists(int slot_id) const {
    std::error_code ec;
    const bool present = std::filesystem::exists(slot_path(directory_, slot_id), ec);
    return present && !ec;
}

// ---------------------------------------------------------------------------
// 版本链迁移（A-06）
//
// 每级迁移把 root 就地改写，使它满足「下一版」的结构约定。返回 false 表示这一级
// 改不动（数据坏到无法升级），调用方据此把该档标为「损坏/不可用」。
// 迁移发生在 JSON 层（而不是反序列化成 SaveSlot 之后再补字段），因为未来可能是
// 字段重命名、结构拆分这类"反序列化器认不出"的改动，只有拿到原始 JSON 才能转。
// ---------------------------------------------------------------------------
namespace {

// v1 -> v2：v2 起 preview_text / saved_at 必须存在。
// 缩略图批次之后的档已经带这两个字段，这里给更早的档补空串兜底，
// 让校验能通过而不是直接判损坏——旧档"字段缺省"应升级而非报废。
bool migrate_v1_to_v2(Json& root, std::string* error) {
    (void)error;
    const Json* preview = root.find("preview_text");
    if (preview == nullptr || preview->type != Json::Type::String) {
        root.set("preview_text", Json::string(std::string()));
    }
    const Json* saved_at = root.find("saved_at");
    if (saved_at == nullptr || saved_at->type != Json::Type::String) {
        root.set("saved_at", Json::string(std::string()));
    }
    root.set("version", Json::from_number(2.0));
    return true;
}

// v2 -> v3：占位示例，演示"再加一级迁移"的成本。
// 当前没有真实的 v3 结构变更，因此这一级只把版本号推进到 3、不改动任何字段。
// 真要发生结构变更时，把字段改写写进这个函数体即可（参考 migrate_v1_to_v2），
// 并把 save_system.h 里的 kSaveFormatVersion 提到 3。
bool migrate_v2_to_v3(Json& root, std::string* error) {
    (void)error;
    root.set("version", Json::from_number(3.0));
    return true;
}

// 版本链注册表：每项把存档从 from_version 升到 from_version+1。
// 新增一级迁移只需在此追加一行 + 写一个上面的函数，旧档自动走完整条链。
constexpr struct {
    int from_version;
    SaveMigrateFn migrate;
} kSaveMigrations[] = {
    {1, migrate_v1_to_v2},
    {2, migrate_v2_to_v3},
};

} // namespace

bool migrate_save_json(Json& root, int from_version, std::string* error) {
    if (root.type != Json::Type::Object) {
        set_error(error, "迁移失败: 存档根节点不是对象");
        return false;
    }
    if (from_version > kSaveFormatVersion) {
        set_error(error, "存档版本过新，无法迁移: v" + std::to_string(from_version));
        return false;
    }
    if (from_version < 1) {
        set_error(error, "非法存档版本: v" + std::to_string(from_version));
        return false;
    }

    int version = from_version;
    while (version < kSaveFormatVersion) {
        SaveMigrateFn step = nullptr;
        for (const auto& entry : kSaveMigrations) {
            if (entry.from_version == version) {
                step = entry.migrate;
                break;
            }
        }
        if (step == nullptr) {
            set_error(error, "缺少从 v" + std::to_string(version) + " 的迁移路径");
            return false;
        }
        if (!step(root, error)) {
            if (error != nullptr) {
                const std::string reason = error->empty() ? "存档迁移失败" : "存档迁移失败: " + *error;
                *error = "v" + std::to_string(version) + " -> v" +
                         std::to_string(version + 1) + "：" + reason;
            }
            return false;
        }
        ++version;
    }
    return true;
}

bool validate_save_slot(const SaveSlot& slot, std::string* error) {
    // 剧情位置是读档恢复的依据，两者缺一就无法 restore，属于真损坏。
    if (slot.scene_id.empty()) {
        set_error(error, "存档缺少剧情位置: scene_id 为空");
        return false;
    }
    if (slot.node_id.empty()) {
        set_error(error, "存档缺少剧情位置: node_id 为空");
        return false;
    }
    // project_name 允许为空（旧档/通用档，见 save_slot_belongs_to），不拦。
    // saved_at 只影响排序与展示，缺了不该报废整档；仅在"明显是垃圾串"时拦下，
    // 避免玩家手改坏文件后排序彻底乱掉。定长校验与 format_save_stamp 同口径。
    if (!slot.saved_at.empty() && slot.saved_at.size() < 16) {
        set_error(error, "存档时间戳格式非法: " + slot.saved_at);
        return false;
    }
    return true;
}

bool save_slot_belongs_to(const SaveSlot& slot, const std::string& current_project) {
    // 判定口径与 load_runner_from_slot 的读档校验一致：只拦「明确属于别人」的档。
    // 槽位没记工程名（旧档、或兜底路径写出的空名档）视为通用档，仍然显示，
    // 否则升级后 dist/build-release 里的存量存档会凭空消失。
    if (current_project.empty() || slot.project_name.empty()) return true;
    return slot.project_name == current_project;
}

std::vector<SaveSlot> filter_slots_by_project(const std::vector<SaveSlot>& slots,
                                              const std::string& current_project) {
    if (current_project.empty()) return slots;
    std::vector<SaveSlot> owned;
    owned.reserve(slots.size());
    for (const SaveSlot& slot : slots) {
        if (save_slot_belongs_to(slot, current_project)) owned.push_back(slot);
    }
    return owned;
}

std::vector<int> order_slots(const std::vector<SaveSlot>& existing, int slot_count,
                             SaveSortMode mode) {
    std::vector<int> order;
    if (slot_count <= 0) return order;
    order.reserve(static_cast<std::size_t>(slot_count));
    for (int i = 1; i <= slot_count; ++i) order.push_back(i);
    if (mode == SaveSortMode::BySlot) return order;

    const auto find = [&](int id) -> const SaveSlot* {
        for (const SaveSlot& slot : existing) {
            if (slot.slot == id) return &slot;
        }
        return nullptr;
    };

    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const SaveSlot* sa = find(a);
        const SaveSlot* sb = find(b);
        if ((sa != nullptr) != (sb != nullptr)) return sa != nullptr; // 有档的排前面
        // saved_at 是定长 "YYYY-MM-DD HH:MM:SS"，字典序即时序，不必解析时间。
        if (sa != nullptr && sb != nullptr && sa->saved_at != sb->saved_at) {
            return sa->saved_at > sb->saved_at;
        }
        return a < b; // 同一秒或都为空：退回槽号，保证顺序稳定可预期
    });
    return order;
}

std::string format_save_stamp(const std::string& saved_at) {
    // 先验证 "YYYY-MM-DD HH:MM" 的形状再裁剪：手改/损坏存档里的任意长字符串
    // 不该被切成莫名片段。只认识本引擎写出的格式，其余原样返回。
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const bool shaped = saved_at.size() >= 16 //
                        && digit(saved_at[0]) && digit(saved_at[1]) //
                        && digit(saved_at[2]) && digit(saved_at[3]) //
                        && saved_at[4] == '-' //
                        && digit(saved_at[5]) && digit(saved_at[6]) //
                        && saved_at[7] == '-' //
                        && digit(saved_at[8]) && digit(saved_at[9]) //
                        && saved_at[10] == ' ' //
                        && digit(saved_at[11]) && digit(saved_at[12]) //
                        && saved_at[13] == ':' //
                        && digit(saved_at[14]) && digit(saved_at[15]);
    return shaped ? saved_at.substr(5, 11) : saved_at;
}

} // namespace gal::game
