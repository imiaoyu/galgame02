#pragma once

// ---------------------------------------------------------------------------
// 存档系统：纯数据结构 + 文件读写，不依赖任何 UI / 图形库。
//
// SaveSlot 与 JSON 字段一一对应；SaveSystem 通过 capture<Runner> 模板从
// StoryRunner 的四个访问器收集运行时状态，从而避免头文件依赖 StoryRunner，
// 也就不会与另一个 agent 正在编写的 story_runner.h 产生编译顺序耦合。
// ---------------------------------------------------------------------------

#include <cstddef>
#include <map>
#include <string>
#include <vector>

namespace gal::core {
struct Json;
} // namespace gal::core

namespace gal::game {

// 槽位编号约定：0 = 自动存档，1..16 = 玩家手动槽（16 兼作快速存档位）。
// 自动存档单开编号而不是占用玩家槽，是因为它会被频繁覆盖：混在里面会让
// "我一共能存 16 个"这件事变得不成立。
inline constexpr int kAutoSaveSlot = 0;
inline constexpr int kManualSlotCount = 16;

// 存档 JSON 的当前版本。save() 一律按这个版本写盘。
// 读取时旧档沿 migrate_save_json 的版本链逐级升到本版本，再校验、再反序列化。
// 发版后一旦要改 SaveSlot 的落盘结构，就把本常量 +1，并在 save_system.cpp 的
// kSaveMigrations 里补一级迁移函数，旧档即可自动升级（见该表上方的说明）。
inline constexpr int kSaveFormatVersion = 2;

struct SaveSlot {
    int slot = 0;
    std::string project_name;
    std::string scene_id;
    std::string node_id;
    std::size_t action_index = 0;
    std::map<std::string, std::string> variables;
    std::string saved_at;    // 本地时间字符串，如 "2026-11-25 17:20:00"
    std::string preview_text; // 存档时当前对白前 40 字，供 UI 显示
    // 存档时的舞台快照，仅用于槽位列表的缩略图与说话人显示（不参与恢复）。
    // 旧存档缺这两个字段时为空串，UI 退化为纯文字。
    std::string background_resource;
    std::string speaker;
};

// 槽位展示顺序。只影响排列，按钮始终作用在真实槽号上。
// 放在这里而不是 UI 头文件里，是因为排序本身是纯数据运算，应该能单独测。
enum class SaveSortMode {
    BySlot,   // 按槽号升序（1..16），空槽也按号排在后面
    ByRecent, // 按存档时间倒序，新建的在前；空槽仍然排在末尾
};

// 给出 1..slot_count 的展示顺序（不含自动存档槽，它单独占一行）。
// existing 只需包含实际存在的槽位，缺失的槽号视为空槽。
std::vector<int> order_slots(const std::vector<SaveSlot>& existing, int slot_count,
                             SaveSortMode mode);

// 判断一个槽位是否属于 current_project，供存档列表按工程过滤复用。
// 判定与 load_runner_from_slot 的读档校验保持同一口径：
//   - 槽位没记工程名（旧档 / 兜底路径写出的空名档）：视为通用档，归当前工程；
//   - current_project 为空（调用方不知工程名）：不过滤，全部显示；
//   - 其余情况按 project_name 严格比对，跨工程槽位返回 false。
// legacy 判定故意放宽，是为了让已有 dist/build-release 的存量存档在升级后仍可见。
bool save_slot_belongs_to(const SaveSlot& slot, const std::string& current_project);

// 过滤出属于 current_project 的槽位（保持原有槽号升序，自动存档槽同样参与过滤）。
std::vector<SaveSlot> filter_slots_by_project(const std::vector<SaveSlot>& slots,
                                              const std::string& current_project);

// "YYYY-MM-DD HH:MM:SS" -> "MM-DD HH:MM"（槽位格子与标题画面的「继续」提示共用）。
// 只裁剪本引擎写出的定长格式；长度/分隔符异常（手改或损坏的档）原样返回，
// 不做裁剪。纯函数，放在这里是为了让无 UI 的单测也能锁住展示口径。
std::string format_save_stamp(const std::string& saved_at);

// ---------------------------------------------------------------------------
// 版本链迁移（A-06）。
//
// 存档的落盘结构一旦在发版后变更，玩家的旧档不能就此打不开。于是把"旧 JSON ->
// 当前 JSON"拆成一串单级迁移：v1->v2、v2->v3 …… 每级只负责相邻两个版本之间的
// 结构差异，按序执行就等价于把任意旧档升到当前版本。
//
// 新增一级迁移的完整成本（以 v2->v3 为例）：
//   1. include/gal/game/save_system.h：kSaveFormatVersion 改成 3；
//   2. src/game/save_system.cpp：kSaveMigrations 表追加一行 {2, migrate_v2_to_v3}，
//      并照抄 migrate_v1_to_v2 的签名写一个 migrate_v2_to_v3（改它的 Json 对象）；
//   3. 需要"读回旧档"的断言时，在 tests/test_engine.cpp 里照 test_save_migration
//      造一份 v2 的 JSON 字符串喂进去即可。
// 不需要动任何调用方：SaveSystem::load 内部自动沿链升级，迁移失败只影响当前档。
//
// 迁移函数返回 false 表示这一级改不动（数据坏到无法升级）；调用方会把该档按
// "损坏/不可用"隔离，绝不让它崩掉程序或污染其它槽位。
using SaveMigrateFn = bool (*)(gal::core::Json& root, std::string* error);

// 把 root 从 from_version 逐级迁移到 kSaveFormatVersion。root 必须已是合法的
// 存档对象（format 已校验通过）。任一级失败即整体失败，error 给出人话原因。
bool migrate_save_json(gal::core::Json& root, int from_version, std::string* error);

// 槽位元数据完整性校验：关键字段（工程归属 / 剧情位置 / 时间戳）是否齐全且合法。
// 通过迁移把 JSON 反序列化成 SaveSlot 后调用；不合法时返回 false 并给出原因，
// 该档按"损坏/不可用"处理（读档失败、列表里标红、仍可删除）。
bool validate_save_slot(const SaveSlot& slot, std::string* error);

// 一个"存在但读不出来"的槽位：损坏的 JSON、迁移失败、元数据校验不过都归到这里。
// 它不该让其它槽位失效，也不该让程序崩——只在界面上标出来，允许玩家删掉它。
struct CorruptSlot {
    int slot = 0;
    std::string reason; // 人话原因，直接可展示给玩家
};

class SaveSystem {
public:
    explicit SaveSystem(std::string directory = "saves/");

    // 写档：序列化为 <directory>/slot_<N>.json；directory 不存在时自动创建。
    // saved_at 由本函数按当前本地时间生成并写入。
    bool save(const SaveSlot& slot, std::string* error) const;

    // 读档：文件不存在 / 损坏 / 迁移失败 / 字段校验不过都会在 error 中给出明确原因。
    bool load(int slot_id, SaveSlot* out, std::string* error) const;

    // 列出所有**可读**槽位（0..16，0 为自动存档），按槽号升序；损坏的槽位会被跳过。
    // 需要连"损坏但占着号"的槽一起拿到（供 UI 标红/允许删除）时改用 list_detailed。
    std::vector<SaveSlot> list(std::string* error) const;

    // list 的加强版：valid_slots 只含可读档，corrupt 含每个损坏槽位及其原因。
    // 两者都按槽号升序；同一个槽不会同时出现在两边。任何单档失败都不抛出、不中断。
    void list_detailed(std::vector<SaveSlot>* valid_slots,
                       std::vector<CorruptSlot>* corrupt) const;

    bool remove(int slot_id, std::string* error) const;
    bool exists(int slot_id) const;

    // 从 StoryRunner 的四个值构造槽位（用模板避免依赖 StoryRunner 类型）。
    template <typename Runner>
    static SaveSlot capture(int slot_id, const std::string& project_name,
                            const std::string& preview, const Runner& runner) {
        SaveSlot s;
        s.slot = slot_id;
        s.project_name = project_name;
        s.scene_id = runner.scene_id();
        s.node_id = runner.node_id();
        s.action_index = runner.action_index();
        s.variables = runner.variables();
        s.preview_text = preview;
        return s;
    }

private:
    std::string directory_;
};

} // namespace gal::game
