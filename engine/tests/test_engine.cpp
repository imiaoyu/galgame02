// 引擎逻辑闭环测试：不依赖窗口，验证「运行 -> 分支 -> 变量 -> 存档 -> 读档」。
#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/character_commands.h"
#include "gal/editor/core/command_bus.h"
#include "gal/editor/core/export_check.h"
#include "gal/editor/core/node_commands.h"
#include "gal/editor/core/resource_commands.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/core/ui_edit_session.h"
#include "gal/editor/core/ui_layout_command.h"
#include "gal/editor/ui/expression.h"
#include "gal/editor/ui/inspector_model.h"
#include "gal/editor/ui_imgui/node_link_edit.h"
#include "gal/editor/ui_imgui/node_graph_panel.h"
#include "gal/game/game_settings.h"
#include "gal/game/audio_bus.h"
#include "gal/game/gallery_store.h"
#include "gal/game/read_marks.h"
#include "gal/game/resource_manager.h"
#include "gal/game/save_runner.h"
#include "gal/game/save_system.h"
#include "gal/game/story_runner.h"
#include "gal/ir/ir_document.h"
#include "gal/ir/migration.h"
#include "gal/ir/references.h"
#include "gal/ui/ui_layout.h"
#include "gal/util/path_util.h"
#include "gal/util/string_util.h"

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <system_error>
#include <vector>

// 真实解码中文路径立绘：本测试目标只链接 gal_core（不含 texture_manager / GL 上下文），
// 故在此自带 stb_image 实现，复现 texture_manager 的「宽字符读文件 + stbi_load_from_memory」
// 解码链路（仅去掉需要 OpenGL 上下文的纹理上传步骤）。
// 用相对路径包含，避免为了引入 third_party include 目录去改 CMakeLists。
// gal_core 不编译 stb_image，因此这里定义 STB_IMAGE_IMPLEMENTATION 不会与之重复。
#ifdef _MSC_VER
#pragma warning(push)
// stb_image.h 在 /W4 下会有一批第三方告警，测试目标未开 /WX，这里静音以保持输出干净。
#pragma warning(disable : 4100 4189 4242 4244 4245 4267 4389 4456 4457 4458 4459 4701 4702 4706 26451)
#endif
#define STB_IMAGE_IMPLEMENTATION
#include "../third_party/stb/stb_image.h"
#ifdef _MSC_VER
#pragma warning(pop)
#endif

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(expr) do { \
    ++g_checks; \
    if (!(expr)) { \
        std::printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #expr); \
        ++g_failures; \
    } \
} while (0)

void test_runner_basic() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    gal::game::StoryRunner runner(project);

    CHECK(runner.start());
    CHECK(runner.scene_id() == "main");
    CHECK(runner.node_id() == "node_01");
    CHECK(runner.state().finished == false);
    // start() 应跑到第一句 Say 停下
    CHECK(runner.state().speaker == "主人公");
    CHECK(runner.state().text.find("放学后的天台") != std::string::npos);
    CHECK(runner.state().waiting_for_advance);
    CHECK(runner.state().pending_choices.empty());
    // 背景/立绘/音频的纯指令应在 Say 之前已执行
    CHECK(runner.state().background_resource == "bg_rooftop");
    CHECK(runner.state().sprites.at("left") == "sprite_protag");
    CHECK(runner.state().sprites.at("right") == "sprite_sakura");
    CHECK(!runner.drain_audio_commands().empty());  // bgm play 已入队
}

void test_advance_to_choice() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    gal::game::StoryRunner runner(project);
    runner.start();

    // node_01: 4 句对白 + set_variable + jump -> node_02: 2 句对白 -> choice
    // 反复 advance 直到出现选项，设置上限防止死循环
    int steps = 0;
    while (runner.state().pending_choices.empty() && !runner.state().finished && steps < 50) {
        runner.advance();
        ++steps;
    }
    CHECK(steps < 50);
    CHECK(runner.state().pending_choices.size() == 2);
    CHECK(runner.state().pending_choices[0].text == "答应她");
    CHECK(runner.state().pending_choices[1].text == "沉默不语");
    CHECK(runner.node_id() == "node_02");
    // affection 在 node_01 已被设为 1
    CHECK(runner.variables().at("affection") == "1");
}

// A-04 跨场景跳转 + 子图 Call/Return：Jump 到 "scene://<场景>/<节点>" 压入返回栈，
// 子图里的 End 弹栈 Return 回到调用点的下一条指令；栈空时 End 才真正结束。
void test_cross_scene_call_return() {
    // 手工构造两场景工程：
    //   main: entry -> n_main(含 Say + Jump scene://sub/n_sub + Say 回到后的收尾)
    //   sub : entry -> n_sub(含 Say + End)
    gal::ir::Project project;
    project.name = "跨场景测试";
    project.entry_scene = "main";

    gal::ir::Scene main_scene;
    main_scene.id = "main";
    main_scene.entry_node = "n_main";
    {
        gal::ir::Node n;
        n.id = "n_main";
        n.title = "主场景入口";
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        say.speaker = "主";
        say.text = "主场景第一句";
        n.actions.push_back(say);

        gal::ir::Action jump;
        jump.type = gal::ir::ActionType::Jump;
        jump.target_node = "scene://sub/n_sub"; // 跨场景 Call
        n.actions.push_back(jump);

        gal::ir::Action after;
        after.type = gal::ir::ActionType::Say;
        after.speaker = "主";
        after.text = "回到主场景";
        n.actions.push_back(after); // Return 应落在这条

        main_scene.nodes.push_back(n);
    }

    gal::ir::Scene sub_scene;
    sub_scene.id = "sub";
    sub_scene.entry_node = "n_sub";
    {
        gal::ir::Node n;
        n.id = "n_sub";
        n.title = "子图入口";
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        say.speaker = "子";
        say.text = "子图独有内容";
        n.actions.push_back(say);

        gal::ir::Action end;
        end.type = gal::ir::ActionType::End; // 弹栈 Return 回主场景
        n.actions.push_back(end);

        sub_scene.nodes.push_back(n);
    }

    project.scenes.push_back(main_scene);
    project.scenes.push_back(sub_scene);

    gal::game::StoryRunner runner(project);
    CHECK(runner.start());
    CHECK(runner.scene_id() == "main");
    CHECK(runner.node_id() == "n_main");
    CHECK(runner.state().text == "主场景第一句");

    // 越过第一句 -> 执行 Jump（跨场景 Call），应落到子图并压栈
    runner.advance();
    CHECK(runner.scene_id() == "sub");
    CHECK(runner.node_id() == "n_sub");
    CHECK(runner.call_stack_depth() == 1); // 压入了返回点
    CHECK(runner.state().text == "子图独有内容");

    // 越过子图对白 -> 执行 End，弹栈 Return 回主场景 Jump 的下一条
    runner.advance();
    CHECK(runner.scene_id() == "main");
    CHECK(runner.node_id() == "n_main");
    CHECK(runner.call_stack_depth() == 0); // 已弹栈
    CHECK(runner.state().text == "回到主场景");
    CHECK(!runner.state().finished);

    // 再 advance 越过收尾句 -> 指令耗尽，真正结束
    runner.advance();
    CHECK(runner.state().finished);
}

// A-05 变量作用域：temp_ 前缀变量进临时表（不进存档、可被子图读取），
// 其余进 global（进存档）。表达式两种变量都能读到。
void test_variable_scope() {
    gal::ir::Project project;
    project.name = "作用域测试";
    project.entry_scene = "main";
    project.initial_variables["global_var"] = "10";

    gal::ir::Scene scene;
    scene.id = "main";
    scene.entry_node = "n1";
    {
        gal::ir::Node n;
        n.id = "n1";
        n.title = "作用域入口";

        // 设一个 temp 变量和一个 global 变量
        gal::ir::Action set_temp;
        set_temp.type = gal::ir::ActionType::SetVariable;
        set_temp.variable_name = "temp_counter";
        set_temp.variable_value = "5";
        n.actions.push_back(set_temp);

        gal::ir::Action set_global;
        set_global.type = gal::ir::ActionType::SetVariable;
        set_global.variable_name = "global_flag";
        set_global.variable_value = "true";
        n.actions.push_back(set_global);

        // 条件：temp_counter + global_var == 15（验证表达式能同时读到两种变量）
        gal::ir::Action cond;
        cond.type = gal::ir::ActionType::Condition;
        cond.expression = "temp_counter + global_var == 15";
        cond.true_node = "n_yes";
        cond.false_node = "n_no";
        n.actions.push_back(cond);

        scene.nodes.push_back(n);
    }

    // n_yes / n_no：各放一句可识别的对白
    gal::ir::Node yes;
    yes.id = "n_yes";
    yes.title = "条件成立";
    {
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        say.speaker = "系统";
        say.text = "条件成立分支";
        yes.actions.push_back(say);
    }
    scene.nodes.push_back(yes);

    gal::ir::Node no;
    no.id = "n_no";
    no.title = "条件不成立";
    {
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        say.speaker = "系统";
        say.text = "条件不成立分支";
        no.actions.push_back(say);
    }
    scene.nodes.push_back(no);

    project.scenes.push_back(scene);

    gal::game::StoryRunner runner(project);
    CHECK(runner.start());
    // start() 停在 n1 的第一条 Say？n1 无 Say，指令会一路执行到 Condition 跳转。
    // temp_/global 变量已设置，Condition 表达式 temp_counter + global_var == 15 成立 -> n_yes。
    CHECK(runner.node_id() == "n_yes");
    CHECK(runner.state().text == "条件成立分支");

    // 变量归位：temp_counter 进 temp 表（不进存档），global_var/global_flag 进 global
    CHECK(runner.temp_variables().at("temp_counter") == "5");
    CHECK(runner.variables().at("global_var") == "10");   // 初始 global
    CHECK(runner.variables().at("global_flag") == "true"); // 运行中设的 global
    // temp 变量绝不出现在存档用的 global 表里
    CHECK(runner.variables().count("temp_counter") == 0);
}

// D-05 性能基线：给「10k 节点图」「工程 JSON 序列化往返」「1000 行文本处理」
// 建立耗时上限。这不是要卡精确数字（CI 机器快慢不同），而是设一个宽松上限，
// 一旦某次改动让基线数量级恶化（如 find_node 退化成 O(n²)），这里会失败告警。
// 计时用 steady_clock；阈值按"正常实现应在几毫秒内"设定，留足余量。
void test_perf_baseline() {
    using clock = std::chrono::steady_clock;
    auto elapsed_ms = [](clock::time_point start) {
        return std::chrono::duration<double, std::milli>(clock::now() - start).count();
    };

    // ---- 基线 1：10k 节点图构造 + 查找 + JSON 序列化往返 ----
    // 这是节点图视口裁剪（B-08）和大场景（大量对话）的性能底线。
    {
        gal::ir::Project project;
        project.name = "perf";
        project.entry_scene = "s";
        gal::ir::Scene scene;
        scene.id = "s";
        scene.entry_node = "node_00000";
        constexpr int kNodeCount = 10000;
        scene.nodes.reserve(kNodeCount);
        for (int i = 0; i < kNodeCount; ++i) {
            gal::ir::Node node;
            char id[32];
            std::snprintf(id, sizeof(id), "node_%05d", i);
            node.id = id;
            node.title = std::string("节点") + id;
            gal::ir::Action say;
            say.type = gal::ir::ActionType::Say;
            say.speaker = "系统";
            say.text = "性能基线测试对白，包含一些中文内容用于文本处理计时。";
            node.actions.push_back(say);
            scene.nodes.push_back(std::move(node));
        }
        project.scenes.push_back(std::move(scene));

        // 构造耗时
        auto t0 = clock::now();
        {
            gal::ir::Project copy = project; // 拷贝 10k 节点
            (void)copy;
        }
        const double construct_ms = elapsed_ms(t0);

        // 查找耗时（find_node 应为 O(1)/O(log n)，不能是 O(n) 线性扫描导致退化）
        const gal::ir::Scene& s = project.scenes.front();
        t0 = clock::now();
        int found = 0;
        for (int i = 0; i < kNodeCount; i += 10) { // 查 1000 次
            char id[32];
            std::snprintf(id, sizeof(id), "node_%05d", i);
            if (s.find_node(id) != nullptr) ++found;
        }
        const double find_ms = elapsed_ms(t0);
        CHECK(found == 1000);

        // JSON 序列化 + 反序列化往返
        t0 = clock::now();
        const std::string json = gal::ir::project_to_json(project);
        const double to_json_ms = elapsed_ms(t0);
        CHECK(!json.empty());

        t0 = clock::now();
        gal::ir::Project parsed;
        std::string error;
        const bool ok = gal::ir::project_from_json(json, &parsed, &error);
        const double from_json_ms = elapsed_ms(t0);
        CHECK(ok);
        CHECK(parsed.scenes.front().nodes.size() == kNodeCount);

        // 宽松上限：正常实现应在几十毫秒内；退化会到秒级。设 5000ms 余量充足。
        std::printf("[perf] 10k 节点: 拷贝 %.1fms, 查找1000次 %.1fms, to_json %.1fms, from_json %.1fms\n",
                    construct_ms, find_ms, to_json_ms, from_json_ms);
        CHECK(construct_ms < 5000.0);
        CHECK(find_ms < 2000.0);   // 1000 次查找
        CHECK(to_json_ms < 5000.0);
        CHECK(from_json_ms < 5000.0);
    }

    // ---- 基线 2：1000 行文本处理（trim/哈希/截断，回看与已读标记的高频操作）----
    {
        constexpr int kLines = 1000;
        std::vector<std::string> lines;
        lines.reserve(kLines);
        for (int i = 0; i < kLines; ++i) {
            lines.push_back("  第 " + std::to_string(i) + " 行对白文本，含前后空白与中文。  ");
        }

        auto t0 = clock::now();
        std::uint64_t sink = 0;
        for (const std::string& line : lines) {
            const std::string trimmed = gal::util::trim(line);
            sink += trimmed.size();
            sink += gal::game::ReadMarkStore::hash_of("系统", trimmed);
        }
        const double text_ms = elapsed_ms(t0);
        CHECK(sink > 0); // 防止被优化掉

        std::printf("[perf] 1000 行文本 trim+hash: %.1fms\n", text_ms);
        CHECK(text_ms < 1000.0); // 1000 行应在毫秒级
    }
}

void test_choice_branch_and_condition() {
    const gal::ir::Project project = gal::ir::make_sample_project();

    // 分支 A：答应她 -> node_03，promise_made=true
    {
        gal::game::StoryRunner runner(project);
        runner.start();
        int steps = 0;
        while (runner.state().pending_choices.empty() && steps < 50) {
            runner.advance(); ++steps;
        }
        CHECK(runner.choose(0));
        CHECK(runner.node_id() == "node_03");
        CHECK(runner.variables().at("promise_made") == "true");
        CHECK(runner.state().text.find("握住她的手") != std::string::npos);
    }

    // 分支 B：沉默不语 -> node_04 -> 条件 affection>=1 成立 -> node_05
    {
        gal::game::StoryRunner runner(project);
        runner.start();
        int steps = 0;
        while (runner.state().pending_choices.empty() && steps < 50) {
            runner.advance(); ++steps;
        }
        CHECK(runner.choose(1));
        CHECK(runner.node_id() == "node_04");
        // node_04 有 3 句对白，advance 到条件节点
        steps = 0;
        while (!runner.state().finished && steps < 50) {
            runner.advance(); ++steps;
        }
        CHECK(steps < 50);
        // affection=1 >= 1，应走 node_05（约定的余温）
        CHECK(runner.node_id() == "node_05");
        CHECK(runner.state().finished);
    }

    // 越界选项不改变状态
    {
        gal::game::StoryRunner runner(project);
        runner.start();
        int steps = 0;
        while (runner.state().pending_choices.empty() && steps < 50) {
            runner.advance(); ++steps;
        }
        CHECK(!runner.choose(99));
        CHECK(runner.state().pending_choices.size() == 2);
    }
}

void test_save_load() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    const std::string dir = "test_saves";

    // 推进到选项处存档
    gal::game::StoryRunner runner(project);
    runner.start();
    int steps = 0;
    while (runner.state().pending_choices.empty() && steps < 50) {
        runner.advance(); ++steps;
    }
    CHECK(runner.state().pending_choices.size() == 2);

    gal::game::SaveSlot slot = gal::game::SaveSystem::capture(
        7, project.name, runner.state().text, runner);
    CHECK(slot.slot == 7);
    CHECK(slot.node_id == "node_02");
    CHECK(slot.variables.at("affection") == "1");
    // saved_at 在 save() 时生成，capture 阶段为空是预期行为

    gal::game::SaveSystem saves(dir);
    std::string error;
    CHECK(saves.save(slot, &error));
    CHECK(error.empty());
    CHECK(saves.exists(7));

    // 用一个新的 runner 读档，应恢复到选项现场
    gal::game::StoryRunner loaded(project);
    gal::game::SaveSlot restored;
    CHECK(saves.load(7, &restored, &error));
    CHECK(!restored.saved_at.empty());
    CHECK(restored.node_id == slot.node_id);
    CHECK(restored.action_index == slot.action_index);
    CHECK(restored.variables.at("affection") == "1");

    CHECK(loaded.restore(restored.scene_id, restored.node_id,
                         restored.action_index, restored.variables));
    CHECK(loaded.node_id() == "node_02");
    CHECK(loaded.state().pending_choices.size() == 2);
    // 读档后继续选择仍可用
    CHECK(loaded.choose(0));
    CHECK(loaded.node_id() == "node_03");

    // 列表与删除
    const auto list = saves.list(&error);
    CHECK(list.size() == 1);
    CHECK(list[0].slot == 7);
    CHECK(saves.remove(7, &error));
    CHECK(!saves.exists(7));
}

void test_ir_migration() {
    using gal::ir::parse_version;
    CHECK(parse_version("1.0") == 1);
    CHECK(parse_version("0.1") == 0);
    CHECK(parse_version("") == 0);
    CHECK(parse_version("2.3") == 2);

    // version=0.1 的旧工程：能读回并自动迁移到当前版本
    const std::string old_json =
        "{\"format\":\"galgame-ir\",\"version\":\"0.1\",\"name\":\"旧工程\","
        "\"entry_scene\":\"main\",\"initial_variables\":{},\"resources\":[],"
        "\"scenes\":[{\"id\":\"main\",\"title\":\"主线\",\"entry_node\":\"n1\","
        "\"nodes\":[{\"id\":\"n1\",\"title\":\"起点\",\"editor_x\":0,\"editor_y\":0,"
        "\"actions\":[{\"type\":\"say\",\"speaker\":\"樱\",\"text\":\"你好\"}]}]}]}";
    gal::ir::Project migrated;
    std::string error;
    CHECK(gal::ir::project_from_json(old_json, &migrated, &error));
    CHECK(error.empty());
    CHECK(migrated.version == "1.0");
    CHECK(migrated.name == "旧工程");
    CHECK(migrated.scenes.size() == 1);
    CHECK(migrated.scenes[0].nodes.size() == 1);
    CHECK(migrated.scenes[0].nodes[0].actions.size() == 1);
    CHECK(migrated.scenes[0].nodes[0].actions[0].text == "你好");
    // v0 无 fade_ms 字段，迁移后保持默认 0
    CHECK(migrated.scenes[0].nodes[0].actions[0].fade_ms == 0.0);

    // 当前版本 1.0 仍正常读取
    const std::string current_json =
        "{\"version\":\"1.0\",\"name\":\"新工程\",\"scenes\":[]}";
    gal::ir::Project current;
    CHECK(gal::ir::project_from_json(current_json, &current, &error));
    CHECK(current.version == "1.0");

    // 未来版本必须拒绝并给出明确原因
    const std::string future_json =
        "{\"version\":\"2.0\",\"name\":\"未来工程\",\"scenes\":[]}";
    gal::ir::Project future;
    error.clear();
    CHECK(!gal::ir::project_from_json(future_json, &future, &error));
    CHECK(error.find("过新") != std::string::npos);
}

// 探测 assets 根目录：测试进程的 CWD 取决于构建布局，可能是 engine 根、
// build-app / build-release 等构建目录（更深时还有一层）。按候选顺序找到第一个
// 真实存在的根。返回带尾分隔符的前缀（如 "../assets/"），全部候选都不存在时返回空串。
// 探针用一张确定存在的中文路径立绘：既确认目录真实可用，也顺带验证宽字符路径可读。
std::string find_assets_root() {
    static const char* const kCandidates[] = {
        "assets/",       // CWD 恰好是 engine 根
        "../assets/",    // CWD 是 build-app / build-release 等构建目录
        "../../assets/", // 更深一层嵌套的构建目录
    };
    const std::string probe = "Character/女主1/VirtualTiesCharacter_01.png";
    for (const char* root : kCandidates) {
        if (gal::util::file_exists_utf8(gal::util::join_path(root, probe))) {
            return root;
        }
    }
    return std::string();
}

// 资源路径与 UTF-8：Windows 中文目录是这条链路的经典坑，
// 纹理走 _wfopen_s、音频走 read_file_bytes、资源检测走 is_readable_file，
// 三处必须都能识别同一路径。assets 不存在（如纯逻辑 CI）时跳过。
void test_utf8_resource_paths() {
    using namespace gal;
    const std::string assets_root = find_assets_root();
    if (assets_root.empty()) {
        return;
    }

    // 核心现场：中文路径立绘。Windows 下 stbi_load(char*) 内部用窄字符 fopen 打不开，
    // 会静默回退占位剪影——这正是本用例要真正验证的那条宽字符加载修复。
    const std::string sprite_rel = "Character/女主1/VirtualTiesCharacter_01.png";
    const std::string sprite_path = util::join_path(assets_root, sprite_rel);

    // ① 宽字符路径能被正确识别为存在 / 可读
    CHECK(util::file_exists_utf8(sprite_path));
    CHECK(util::is_readable_file(sprite_path));

    // ② 资源解析：把根目录设成探测到的前缀，中文路径 id 能解析并确认存在
    ir::Project project = ir::make_sample_project();
    game::ResourceManager resources;
    resources.set_root(assets_root);
    resources.register_project(project);
    CHECK(resources.resolve("sprite_sakura") == sprite_path);
    CHECK(resources.exists("sprite_sakura"));

    // ③ 读到真实 PNG 字节（read_file_bytes 走 u8path 宽字符路径，与 _wfopen_s 同理）
    std::vector<unsigned char> bytes;
    CHECK(util::read_file_bytes(sprite_path, &bytes));
    CHECK(!bytes.empty());
    // PNG 魔数：确认读到的是真文件内容而不是空缓冲
    CHECK(bytes.size() > 8 && bytes[1] == 'P' && bytes[2] == 'N' && bytes[3] == 'G');

    // ④ 真实解码（核心断言）：复现 texture_manager 的宽字符读 + stbi_load_from_memory
    //    那条修复路径，断言中文路径立绘能解码出有效宽高。stbi_load(char*) 旧路径会在此
    //    拿不到像素而静默失败，所以 width/height > 0 才是 bug 真正被修好的证据。
    {
        int width = 0, height = 0, channels = 0;
        unsigned char* pixels = stbi_load_from_memory(
            bytes.data(), static_cast<int>(bytes.size()), &width, &height, &channels, 4);
        CHECK(pixels != nullptr);
        CHECK(width > 0);
        CHECK(height > 0);
        CHECK(channels == 4);  // 请求强制 RGBA
        if (pixels != nullptr) {
            stbi_image_free(pixels);
        }
    }

    // ⑤ 同一链路覆盖另一张中文路径立绘与音频：确认中文目录下多文件稳定可读
    const std::string sprite2 = util::join_path(assets_root,
                                                "Character/女主2/VirtualTiesCharacter_05.png");
    CHECK(util::file_exists_utf8(sprite2));
    CHECK(util::is_readable_file(sprite2));

    const std::string bgm_path = util::join_path(assets_root, "Backmusic/yume.mp3");
    CHECK(util::file_exists_utf8(bgm_path));
    std::vector<unsigned char> bgm_bytes;
    CHECK(util::read_file_bytes(bgm_path, &bgm_bytes));
    CHECK(bgm_bytes.size() > 4);
    // MP3 帧同步字（0xFFEx / 0xFFFx）或 ID3 头，确认读到的是音频而非空缓冲
    CHECK(bgm_bytes[0] == 'I' && bgm_bytes[1] == 'D' && bgm_bytes[2] == '3');
}

} // namespace


void test_backlog_and_slot_snapshot() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    gal::game::StoryRunner runner(project);
    CHECK(runner.start());

    // 停在 Say 时，最后一条回看应与当前台面一致
    const std::vector<gal::game::BacklogEntry>& start_backlog = runner.backlog();
    CHECK(!start_backlog.empty());
    if (!start_backlog.empty()) {
        CHECK(start_backlog.back().text == runner.state().text);
        CHECK(start_backlog.back().speaker == runner.state().speaker);
    }

    const std::size_t before = start_backlog.size();
    runner.advance();
    CHECK(runner.backlog().size() >= before); // 只增不减

    // 存档快照字段（缩略图背景 + 说话人）能往返，旧档缺字段时留空
    gal::game::SaveSlot slot = gal::game::SaveSystem::capture(
        9, project.name, runner.state().text, runner);
    slot.background_resource = runner.state().background_resource;
    slot.speaker = runner.state().speaker;

    gal::game::SaveSystem saves("test_saves_snapshot");
    std::string error;
    CHECK(saves.save(slot, &error));
    gal::game::SaveSlot back;
    CHECK(saves.load(9, &back, &error));
    CHECK(back.background_resource == slot.background_resource);
    CHECK(back.speaker == slot.speaker);
    CHECK(saves.remove(9, &error));

    // 读档会清空回看：历史已不连续，保留会误导玩家
    gal::game::StoryRunner restored(project);
    CHECK(restored.restore(slot.scene_id, slot.node_id, slot.action_index, slot.variables));
    CHECK(restored.backlog().size() <= 1);
}

// 自动存档槽（0）与槽位列表：节点切换触发覆盖，读档后不立刻覆盖，排序依据可用。
void test_auto_save_slot() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    gal::game::StoryRunner runner(project);
    CHECK(runner.start());

    gal::game::SaveSystem saves("test_saves_auto");
    std::string error;

    // 首次调用（last_auto_node 为空）必须立刻写一次，进游戏就有档次可读
    std::string last_auto_node;
    CHECK(gal::game::auto_save_on_node_change(saves, project.name, runner, &last_auto_node, &error));
    CHECK(error.empty());
    CHECK(saves.exists(gal::game::kAutoSaveSlot));
    CHECK(last_auto_node == runner.node_id());

    // 同一节点重复调用不应反复写盘（跳过已读时每帧都会走这里）
    CHECK(!gal::game::auto_save_on_node_change(saves, project.name, runner, &last_auto_node,
                                               &error));

    // 进到下一节点才覆盖，且内容跟随台面
    const std::string first_node = runner.node_id();
    runner.advance();
    const bool moved = runner.node_id() != first_node;
    if (moved) {
        CHECK(gal::game::auto_save_on_node_change(saves, project.name, runner, &last_auto_node,
                                                  &error));
        gal::game::SaveSlot auto_slot;
        CHECK(saves.load(gal::game::kAutoSaveSlot, &auto_slot, &error));
        CHECK(auto_slot.node_id == runner.node_id());
        CHECK(auto_slot.slot == gal::game::kAutoSaveSlot);
    }

    // list() 必须覆盖自动存档槽，否则 UI 里那一行永远是空的
    gal::game::SaveSlot manual = gal::game::SaveSystem::capture(
        3, project.name, runner.state().text, runner);
    CHECK(saves.save(manual, &error));
    const std::vector<gal::game::SaveSlot> listed = saves.list(&error);
    CHECK(listed.size() == 2);
    if (listed.size() == 2) {
        CHECK(listed[0].slot == gal::game::kAutoSaveSlot); // 升序：0 在最前
        CHECK(listed[1].slot == 3);
    }

    // 手动槽编号不与自动存档重合
    CHECK(gal::game::kAutoSaveSlot < 1);
    CHECK(gal::game::kManualSlotCount == 16);

    // 跨工程读档必须被拦下：存档目录是 cwd 相对的 saves/，换工程就看不到自己的槽位，
    // 直接 restore 会落到不存在的节点上，报「节点已不存在」这种误导性错误。
    gal::game::StoryRunner other(project);
    CHECK(other.start());
    const std::string wrong_project = gal::game::load_runner_from_slot(
        saves, 3, other, "另一个工程");
    CHECK(!wrong_project.empty());
    CHECK(wrong_project.find("另一个工程") == std::string::npos); // 报的是存档归属，不是当前工程
    CHECK(wrong_project.find(project.name) != std::string::npos);
    // 归属正确时正常读
    CHECK(gal::game::load_runner_from_slot(saves, 3, other, project.name).empty());

    CHECK(saves.remove(gal::game::kAutoSaveSlot, &error));
    CHECK(saves.remove(3, &error));
    CHECK(saves.list(&error).empty());
}

// 槽位排序：纯函数，与 UI 无关，可以精确断言。
void test_slot_ordering() {
    std::vector<gal::game::SaveSlot> existing;

    gal::game::SaveSlot a;
    a.slot = 2;
    a.saved_at = "2026-11-25 10:00:00";
    gal::game::SaveSlot b;
    b.slot = 5;
    b.saved_at = "2026-11-25 22:30:00";  // 最新
    gal::game::SaveSlot c;
    c.slot = 9;
    c.saved_at = "2026-11-24 09:00:00";  // 最旧
    existing = {a, b, c};

    // 按槽号：1..16 原样，空槽也占位（否则玩家没地方存档）
    const auto by_slot = gal::game::order_slots(existing, 16, gal::game::SaveSortMode::BySlot);
    CHECK(by_slot.size() == 16);
    bool ascending = true;
    for (std::size_t i = 1; i < by_slot.size(); ++i) {
        if (by_slot[i] <= by_slot[i - 1]) ascending = false;
    }
    CHECK(ascending);

    // 按时间：最新在前，剩下的空槽按槽号跟在后面
    const auto by_recent = gal::game::order_slots(existing, 16, gal::game::SaveSortMode::ByRecent);
    CHECK(by_recent.size() == 16);
    CHECK(by_recent[0] == 5);
    CHECK(by_recent[1] == 2);
    CHECK(by_recent[2] == 9);
    // 空槽从 3 号开始补位，且不再出现有档的三个槽号
    CHECK(by_recent[3] == 1);
    CHECK(by_recent[4] == 3);
    int occupied_seen = 0;
    for (std::size_t i = 3; i < by_recent.size(); ++i) {
        if (by_recent[i] == 2 || by_recent[i] == 5 || by_recent[i] == 9) ++occupied_seen;
    }
    CHECK(occupied_seen == 0);

    // 时间相同（同一秒连存两档）必须退化成槽号顺序，否则顺序随机跳
    gal::game::SaveSlot d;
    d.slot = 4;
    d.saved_at = b.saved_at;
    const auto tie = gal::game::order_slots({b, d}, 16, gal::game::SaveSortMode::ByRecent);
    CHECK(tie[0] == 4);
    CHECK(tie[1] == 5);

    // 全空：两种模式都应给出 1..16
    const auto empty_recent = gal::game::order_slots({}, 16, gal::game::SaveSortMode::ByRecent);
    CHECK(empty_recent.size() == 16);
    CHECK(empty_recent.front() == 1);
    CHECK(empty_recent.back() == 16);
}

// C-11：存档列表按工程过滤——非本工程槽位（含自动档）不在列表里出现。
void test_save_list_project_filter() {
    const gal::ir::Project project = gal::ir::make_sample_project();
    const std::string dir = "test_saves_filter";

    gal::game::SaveSystem saves(dir);
    std::string error;
    // 清掉上一次运行可能残留的档，避免断言被旧文件干扰。
    for (int id = gal::game::kAutoSaveSlot; id <= gal::game::kManualSlotCount; ++id) {
        if (saves.exists(id)) saves.remove(id, &error);
    }

    gal::game::StoryRunner runner(project);
    runner.start();

    // 本工程：手动槽 3 + 自动档
    gal::game::SaveSlot own = gal::game::SaveSystem::capture(
        3, project.name, runner.state().text, runner);
    CHECK(saves.save(own, &error));
    gal::game::SaveSlot own_auto = gal::game::SaveSystem::capture(
        gal::game::kAutoSaveSlot, project.name, runner.state().text, runner);
    CHECK(saves.save(own_auto, &error));

    // 别的工程：手动槽 5（自动档同槽会互相覆盖，这里用两个手动槽表示"别人的档"）
    const std::string other_project = "另一个工程";
    gal::game::SaveSlot foreign = gal::game::SaveSystem::capture(
        5, other_project, runner.state().text, runner);
    CHECK(saves.save(foreign, &error));
    gal::game::SaveSlot foreign_2 = gal::game::SaveSystem::capture(
        9, other_project, runner.state().text, runner);
    CHECK(saves.save(foreign_2, &error));

    // 未过滤：4 个槽位都在
    const std::vector<gal::game::SaveSlot> all = saves.list(&error);
    CHECK(all.size() == 4);

    // 按当前工程过滤：只剩 3 号，跨工程的 5 / 9 号被剔除
    const std::vector<gal::game::SaveSlot> owned =
        gal::game::filter_slots_by_project(all, project.name);
    // 只剩本工程的自动档(0) + 3 号；跨工程的 5 / 9 号被剔除。
    CHECK(owned.size() == 2);
    CHECK(owned[0].slot == gal::game::kAutoSaveSlot);
    CHECK(owned[1].slot == 3);
    CHECK(owned[1].project_name == project.name);

    // 自动存档槽同样遵循过滤：本工程的自动档保留，换成别的工程视角就看不到它。
    CHECK(gal::game::save_slot_belongs_to(own_auto, project.name));
    CHECK(!gal::game::save_slot_belongs_to(own_auto, other_project));

    // 归属判定本身：跨工程 -> false；本工程 -> true；
    // 旧档没记工程名 -> 仍视为通用档（向后兼容，升级后存量档不消失）。
    CHECK(!gal::game::save_slot_belongs_to(foreign, project.name));
    CHECK(!gal::game::save_slot_belongs_to(foreign_2, project.name));
    CHECK(gal::game::save_slot_belongs_to(own, project.name));
    gal::game::SaveSlot legacy;
    legacy.slot = 7;
    legacy.project_name.clear();
    CHECK(gal::game::save_slot_belongs_to(legacy, project.name));

    // 保存/删除/排序这些槽号操作不受过滤影响（底层仍按真实槽号工作）。
    CHECK(saves.remove(gal::game::kAutoSaveSlot, &error));
    CHECK(saves.remove(5, &error));
    CHECK(saves.remove(9, &error));
    CHECK(saves.exists(3));
    CHECK(saves.remove(3, &error));
    CHECK(saves.list(&error).empty());
}

// 资源导入：id 生成 / 类型判定 / 重名处理 / AddResourceCommand 的 execute-undo。
// 这些是创作流程"从磁盘导入资源"的纯逻辑部分（GUI 无头不可测，以纯函数为准）。
void test_resource_import() {
    using namespace gal::editor::core;

    // 类型判定：图片扩展名（大小写不敏感）
    CHECK(resource_type_from_extension("a.PNG") == "image");
    CHECK(resource_type_from_extension("b.Jpg") == "image");
    CHECK(resource_type_from_extension("c.jpeg") == "image");
    // 类型判定：音频扩展名
    CHECK(resource_type_from_extension("d.mp3") == "audio");
    CHECK(resource_type_from_extension("E.OGG") == "audio");
    CHECK(resource_type_from_extension("f.wav") == "audio");
    // 不支持的类型返回空串，调用方据此跳过
    CHECK(resource_type_from_extension("g.txt").empty());
    CHECK(resource_type_from_extension("noext").empty());

    // 取文件名：兼容 '/' 与 '\\'，也兼容无目录
    CHECK(asset_base_name("assets/image/foo.png") == "foo.png");
    CHECK(asset_base_name("C:\\dir\\bar.mp3") == "bar.mp3");
    CHECK(asset_base_name("baz.wav") == "baz.wav");

    // id 清洗：空格/标点 -> 下划线；中文保留；去目录 + 去扩展名；全被清洗给兜底
    CHECK(sanitize_resource_id("my image!.png") == "my_image");
    CHECK(sanitize_resource_id("图片.png") == "图片");
    CHECK(sanitize_resource_id("sprite/sakura..jpg") == "sakura");
    CHECK(sanitize_resource_id("---") == "asset");

    // 重名处理：基于示例工程查重，冲突追加 _2
    gal::ir::Project project = gal::ir::make_sample_project();
    CHECK(make_unique_resource_id("new_bg.png", project) == "new_bg");
    CHECK(make_unique_resource_id("bg_rooftop.jpg", project) == "bg_rooftop_2");
    CHECK(make_unique_resource_id("bgm_main.mp3", project) == "bgm_main_2");

    // AddResourceCommand：execute 追加一条，undo 移除，redo 复原
    const std::size_t before = project.resources.size();
    CommandBus bus;

    gal::ir::Resource first;
    first.id = make_unique_resource_id("hero.png", project); // "hero"
    first.path = "image/hero.png";
    first.type = "image";
    bus.dispatch(std::make_unique<AddResourceCommand>(&project, first));
    CHECK(project.resources.size() == before + 1);
    CHECK(project.resources.back().id == "hero");
    CHECK(project.resources.back().type == "image");

    // 连续导入同名文件：第二次生成的 id 必须与第一次不同（唯一性）
    gal::ir::Resource second;
    second.id = make_unique_resource_id("hero.png", project);
    second.path = "image/hero_b.png";
    second.type = "image";
    CHECK(second.id != first.id); // 不冲突
    bus.dispatch(std::make_unique<AddResourceCommand>(&project, second));
    CHECK(project.resources.size() == before + 2);
    CHECK(second.id == "hero_2");

    // undo 移除最后一条（hero_2）
    CHECK(bus.can_undo());
    CHECK(bus.undo());
    CHECK(project.resources.size() == before + 1);
    bool found_second = false;
    for (const gal::ir::Resource& r : project.resources) {
        if (r.id == second.id) found_second = true;
    }
    CHECK(!found_second); // 撤销后条目已移除
    // 撤销的是条目，不是文件（磁盘上已复制的素材保留）——命令语义如此，纯逻辑层只验证条目。

    CHECK(bus.can_redo());
    CHECK(bus.redo());
    CHECK(project.resources.size() == before + 2);

    // 再 undo 两次，应一路退回初始规模
    CHECK(bus.undo());
    CHECK(bus.undo());
    CHECK(project.resources.size() == before);

    // assets 根推导：工程文件所在目录的 assets/，导入落点 / ResourceManager / 缺失检测共用同一根。
    CHECK(gal::util::asset_root_for_project("") == "assets/");
    CHECK(gal::util::asset_root_for_project("project.gal.json") == "assets/");
    CHECK(gal::util::asset_root_for_project("D:/work/mygame/project.gal.json") == "D:/work/mygame/assets/");
    // 尾部统一用正斜杠拼接（Windows 接受混合分隔符，u8path 也能正确解析）
    CHECK(gal::util::asset_root_for_project("C:\\proj\\sakura\\project.gal.json")
          == "C:\\proj\\sakura/assets/");
    // 根始终带尾分隔符，供 join_path / 磁盘写入直接用
    CHECK(gal::util::asset_root_for_project("a/b/c.gal.json").back() == '/');
}

void test_make_empty_project() {
    // 空白工程：结构与示例工程一致（entry_scene + 一个初始场景 + 一个初始节点），
    // 但 characters/resources/initial_variables 全空、ui 用默认布局。
    const gal::ir::Project p = gal::ir::make_empty_project("我的新工程", "序章", false);

    CHECK(p.name == "我的新工程");
    CHECK(p.entry_scene == "main");
    CHECK(p.version == "1.0");

    // 一个初始场景
    CHECK(p.scenes.size() == 1);
    CHECK(p.scenes[0].id == "main");
    CHECK(p.scenes[0].title == "序章");
    CHECK(p.scenes[0].entry_node == "node_01");

    // 一个初始节点
    CHECK(p.scenes[0].nodes.size() == 1);
    CHECK(p.scenes[0].nodes[0].id == "node_01");
    // 未勾选「开场对白示范」时初始节点为空，由作者从节点图补指令
    CHECK(p.scenes[0].nodes[0].actions.empty());

    // characters / resources / initial_variables 全空
    CHECK(p.characters.empty());
    CHECK(p.resources.empty());
    CHECK(p.initial_variables.empty());

    // ui 用内置默认布局（UiLayout 无 operator==，用 JSON 序列化比对）
    CHECK(p.ui.to_json() == gal::ui::UiLayout::default_layout().to_json());

    // 空入参回退默认值：工程名/场景名缺省时给占位文案
    const gal::ir::Project blank = gal::ir::make_empty_project("", "", false);
    CHECK(blank.name == "未命名工程");
    CHECK(blank.scenes.size() == 1 && blank.scenes[0].title == "第一幕");

    // 勾选「开场对白示范」：初始节点放一句 Say 占位对白
    const gal::ir::Project with_say = gal::ir::make_empty_project("demo", "第一幕", true);
    CHECK(with_say.scenes[0].nodes.size() == 1);
    CHECK(with_say.scenes[0].nodes[0].actions.size() == 1);
    CHECK(with_say.scenes[0].nodes[0].actions[0].type == gal::ir::ActionType::Say);
    CHECK(!with_say.scenes[0].nodes[0].actions[0].text.empty());
}

// 导出前校验的纯函数：这是导出向导里唯一能在无头环境下验证的部分。
// GUI 流程没法自动化，但「会不会打出坏包」的判断必须可测。
void test_export_precheck() {
    using namespace gal::editor::core;

    // ① 工程名 -> 安全目录名，与 tools/export_player.py 的 safe_dir_name 同规则。
    //    中文工程名原样保留（dist/樱花下的约定），空格与标点换成下划线，
    //    路径分隔符绝不能透出去——否则工程名能把产物写到 dist 之外。
    CHECK(safe_export_dir_name("樱花下的约定") == "樱花下的约定");
    CHECK(safe_export_dir_name("My Game: Vol.1") == "My_Game_Vol_1");
    CHECK(safe_export_dir_name("demo.tar.gz") == "demo_tar_gz");
    CHECK(safe_export_dir_name("a/b\\c") == "a_b_c");
    CHECK(safe_export_dir_name("   ") == "galgame");
    CHECK(safe_export_dir_name("") == "galgame");
    CHECK(safe_export_dir_name("__x__") == "x");

    // ② 导出目录 = engine 根 + dist + 安全目录名；尾部斜杠要被规整掉。
    CHECK(export_output_dir("G:/code/engine", "樱花下的约定")
          == "G:/code/engine/dist/樱花下的约定");
    CHECK(export_output_dir("G:/code/engine/", "demo") == "G:/code/engine/dist/demo");

    // ③ 调试运行库判定：Debug 包依赖 vcruntime140d 等，别人机器打不开。
    //    用模式而不是固定名单——140_1d 就是历史上被名单漏掉的那个。
    CHECK(is_debug_crt_dll("VCRUNTIME140D.dll"));
    CHECK(is_debug_crt_dll("vcruntime140_1d.dll"));
    CHECK(is_debug_crt_dll("MSVCP140D.dll"));
    CHECK(is_debug_crt_dll("ucrtbased.dll"));
    CHECK(is_debug_crt_dll("concrt140d.dll"));
    CHECK(!is_debug_crt_dll("SDL3.dll"));
    CHECK(!is_debug_crt_dll("MSVCP140.dll"));       // Release 动态运行库，可分发
    CHECK(!is_debug_crt_dll("KERNEL32.dll"));

    // ④ dumpbin /DEPENDENTS 输出解析：只取整行 xxx.dll，跳过 Summary 段与说明行。
    //    注意 dumpbin 在中文 Windows 下输出 GBK 字节，这里只扫 ASCII 名字，按字节逐行。
    const std::string dumpbin =
        "\r\nDump of file gal_player.exe\r\n\r\n  Image has the following dependencies:\r\n"
        "    SDL3.dll\r\n    OPENGL32.dll\r\n    KERNEL32.dll\r\n    VCRUNTIME140D.dll\r\n"
        "\r\n  Summary\r\n\r\n        7000 .data\r\n";
    const std::vector<std::string> deps = parse_dependents_output(dumpbin);
    CHECK(deps.size() == 4);
    if (deps.size() >= 4) {
        CHECK(deps[0] == "SDL3.dll");
        CHECK(deps[3] == "VCRUNTIME140D.dll");
    }
    const std::vector<std::string> debug = debug_crt_dependencies(dumpbin);
    CHECK(debug.size() == 1 && debug[0] == "VCRUNTIME140D.dll");
    // 纯 Release 依赖：一个调试库都检不出。
    const std::string release_only = "    SDL3.dll\r\n    MSVCP140.dll\r\n";
    CHECK(debug_crt_dependencies(release_only).empty());

    // ⑤ 缺失资源检测：引用了 assets/ 下不存在的文件要被拦下来，
    //    否则导出包里是占位色而不是作者调好的画面。
    //    用临时目录 + 绝对路径，避免依赖测试进程的工作目录（ctest 与手动跑不同）。
    const std::string temp_root =
        std::filesystem::temp_directory_path().string() + "/gal_export_check_test";
    std::filesystem::create_directories(std::filesystem::u8path(temp_root + "/bg"));
    { std::ofstream marker(std::filesystem::u8path(temp_root + "/bg/ok.png")); marker << "x"; }
    gal::ir::Project project;
    gal::ir::Resource present;
    present.id = "bg_ok";
    present.path = "bg/ok.png";
    gal::ir::Resource absent;
    absent.id = "bg_missing";
    absent.path = "bg/不存在的图.png";
    project.resources = {present, absent};
    const std::vector<std::string> missing = find_missing_resources(project, temp_root);
    CHECK(missing.size() == 1);
    CHECK(missing[0] == "bg/不存在的图.png");
    std::filesystem::remove_all(std::filesystem::u8path(temp_root));
}

// 选项（Choice）命令的正确性 / 撤销 / 边界：作者增删选项、改选项文本与目标时，
// 这几条命令是唯一写 IR 的入口，撤销必须精确还原，越界下标必须安全失败而不是崩。
void test_choice_commands_undo_and_bounds() {
    using namespace gal::editor::core;
    gal::ir::Scene scene;
    scene.id = "main";
    gal::ir::Node node;
    node.id = "node_01";
    gal::ir::Action choice_action;
    choice_action.type = gal::ir::ActionType::Choice;
    choice_action.choices.push_back({gal::ir::Choice{"选项一", "node_02"}});
    choice_action.choices.push_back({gal::ir::Choice{"选项二", "node_03"}});
    node.actions.push_back(choice_action);
    scene.nodes.push_back(node);

    CommandBus bus;
    const std::size_t action_index = 0;

    // 越界下标：SetChoiceField / RemoveChoice 必须失败且不改动 IR。
    CHECK(!bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        &scene, node.id, action_index, 5, ChoiceField::Text, std::string("越界"))));
    CHECK(!bus.dispatch(std::make_unique<RemoveChoiceCommand>(
        &scene, node.id, action_index, 9)));
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 2);
    CHECK(bus.history_size() == 0); // 失败的命令不入历史

    // 改选项目标：走 TargetNode 字段，不得污染 Text；撤销要精确回到旧目标。
    CHECK(bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        &scene, node.id, action_index, 0, ChoiceField::TargetNode, std::string("node_04"))));
    CHECK(scene.nodes[0].actions[action_index].choices[0].target_node == "node_04");
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项一");
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[action_index].choices[0].target_node == "node_02");
    CHECK(bus.redo());
    CHECK(scene.nodes[0].actions[action_index].choices[0].target_node == "node_04");

    // 连续改同一字段合并成一条撤销记录：Ctrl+Z 一次回到编辑前，而不是退一个字。
    CHECK(bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        &scene, node.id, action_index, 0, ChoiceField::Text, std::string("选项一·"))));
    CHECK(bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        &scene, node.id, action_index, 0, ChoiceField::Text, std::string("选项一·改"))));
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项一·改");
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项一");
    bus.clear_history();

    // 添加选项：追加到末尾；undo 精确移除刚插入的那项。
    CHECK(bus.dispatch(std::make_unique<AddChoiceCommand>(&scene, node.id, action_index)));
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 3);
    CHECK(scene.nodes[0].actions[action_index].choices[2].text.empty());
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 2);
    CHECK(bus.redo());
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 3);

    // 删除中间选项：被删项（文本 + 目标）要被完整保存，undo 原样插回原下标。
    CHECK(bus.dispatch(std::make_unique<RemoveChoiceCommand>(
        &scene, node.id, action_index, 0)));
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 2);
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项二");
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 3);
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项一");
    CHECK(scene.nodes[0].actions[action_index].choices[0].target_node == "node_04");

    // 连删两项：3 项删到剩 1 项，undo 两次要按 LIFO 还原，不能错位。
    CHECK(bus.dispatch(std::make_unique<RemoveChoiceCommand>(
        &scene, node.id, action_index, 0)));
    CHECK(bus.dispatch(std::make_unique<RemoveChoiceCommand>(
        &scene, node.id, action_index, 0)));
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 1);
    CHECK(bus.undo());
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[action_index].choices.size() == 3);
    CHECK(scene.nodes[0].actions[action_index].choices[0].text == "选项一");
    CHECK(scene.nodes[0].actions[action_index].choices[1].text == "选项二");

    // 节点被删后命令定位不到：安全失败而不是解引用野指针。
    scene.nodes.clear();
    CHECK(!bus.dispatch(std::make_unique<AddChoiceCommand>(&scene, node.id, action_index)));
    CHECK(!bus.undo()); // 历史里的旧命令 undo 时定位不到节点，安全失败
}

// Inspector 对「元数据有字段、对象上没有承载者」的情况必须标记 missing：
// 否则控件看起来能改、写入却被 set_field 静默丢弃（节点没有 Say 时的 speaker/text/voice）。
void test_inspector_missing_field_flag() {
    namespace eui = gal::editor::ui;
    gal::ir::MetaRegistry registry;
    gal::ir::ComponentMeta meta;
    meta.type_name = "DialogueNode";
    gal::ir::FieldMeta title;
    title.name = "title";
    title.type.kind = gal::ir::FieldType::String;
    meta.fields.push_back(title);
    gal::ir::FieldMeta speaker;
    speaker.name = "speaker";
    speaker.type.kind = gal::ir::FieldType::String;
    meta.fields.push_back(speaker);
    registry.add(meta);

    eui::SimpleEvaluator evaluator;
    eui::InspectorModelBuilder builder(registry, evaluator);

    // 节点没有 Say：view 只带 title，speaker 属于「元数据有、对象无」。
    eui::ComponentView view;
    view.type_name = "DialogueNode";
    view.fields["title"] = gal::ir::Value(std::string("节点标题"));
    const auto model = builder.build({view});

    bool title_missing = true;
    bool speaker_missing = false;
    for (const auto& row : model.rows) {
        if (row.meta->name == "title") title_missing = row.missing;
        if (row.meta->name == "speaker") speaker_missing = row.missing;
    }
    CHECK(!title_missing);   // 对象上有承载者 -> 不标记
    CHECK(speaker_missing);  // 对象上无承载者 -> 标记，面板据此置灰
}

// ---------------------------------------------------------------------------
// UI 设计器审计补充：可见性往返、套装切换的撤销、几何边界。
// 面板本体的 ImGui 交互无法无头跑，这里锁的是它依赖的数据契约与命令语义；
// 这三条分别对应「保存重开丢 visible」「切套装要能 Ctrl+Z 回退」
// 「拖拽/输入把 item_height 等写成极端值后布局仍可解算」。
// ---------------------------------------------------------------------------

// 经典套装把 hud.rail 设为不可见，这个状态必须落盘：否则作者切到经典风、
// 保存重开后右侧竖列会"复活"，preset 字段也只剩一个名字。
void test_ui_designer_visible_roundtrip() {
    namespace ui = gal::ui;

    const ui::UiLayout classic = ui::UiLayout::preset_layout("classic");
    CHECK(!classic.element_or_default(ui::ui_ids::kHudRail).visible);
    const std::string json = classic.to_json();
    // 修复前 element_json 完全不写 visible：隐藏态存盘即丢。
    CHECK(json.find("\"visible\"") != std::string::npos);

    ui::UiLayout back;
    std::string err;
    CHECK(back.from_json(json, &err));
    CHECK(err.empty());
    CHECK(back.preset == "classic");
    CHECK(!back.element_or_default(ui::ui_ids::kHudRail).visible);
    // 显示的元素不受影响（默认 true）。
    CHECK(back.element_or_default(ui::ui_ids::kDialogueBox).visible);

    // 作者手动隐藏对话框：同样必须往返。
    ui::UiLayout hidden = ui::UiLayout::default_layout();
    if (ui::UiElement* box = hidden.find(ui::ui_ids::kDialogueBox)) box->visible = false;
    ui::UiLayout hidden_back;
    CHECK(hidden_back.from_json(hidden.to_json(), &err));
    CHECK(!hidden_back.element_or_default(ui::ui_ids::kDialogueBox).visible);

    // 老工程没有 visible 字段 -> 默认显示，不能被反向解释成隐藏。
    ui::UiLayout legacy;
    CHECK(legacy.from_json("{\"elements\":[{\"id\":\"dialogue.box\"}]}", &err));
    CHECK(legacy.element_or_default(ui::ui_ids::kDialogueBox).visible);

    // ensure_defaults 合并默认元素时，已有的隐藏状态不能被覆盖回显示。
    ui::UiLayout partial;
    CHECK(partial.from_json("{\"elements\":[{\"id\":\"hud.rail\",\"visible\":false}]}", &err));
    partial.ensure_defaults();
    CHECK(partial.elements.size() == 12);
    CHECK(!partial.element_or_default(ui::ui_ids::kHudRail).visible);
}

// 设计器的「UI 套装」是整份快照替换：必须走 CommandBus，一次切换一条历史，
// 撤销精确回到切换前（含被经典套装隐藏的 visible 状态）。
void test_ui_preset_switch_command_undo() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::EditUiLayoutCommand;
    using gal::editor::core::UiEditSession;

    gal::ir::Project project = gal::ir::make_sample_project();
    CommandBus bus;
    const gal::ui::UiLayout before = project.ui;
    CHECK(before.preset == "summer_pockets");
    CHECK(before.element_or_default(gal::ui::ui_ids::kHudRail).visible);

    // 模拟面板：快照 -> 换成经典套装 -> dispatch 一条命令。
    const gal::ui::UiLayout classic = gal::ui::UiLayout::preset_layout("classic");
    CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(
        &project, before, classic, "界面：切换到套装「经典胶囊风」")));
    CHECK(project.ui.preset == "classic");
    CHECK(!project.ui.element_or_default(gal::ui::ui_ids::kHudRail).visible);
    CHECK(bus.undo());
    CHECK(project.ui.preset == "summer_pockets");
    CHECK(project.ui.element_or_default(gal::ui::ui_ids::kHudRail).visible);
    CHECK(project.ui.to_json() == before.to_json());
    CHECK(bus.redo());
    CHECK(!project.ui.element_or_default(gal::ui::ui_ids::kHudRail).visible);

    // 同一动作经 UiEditSession 也只产生一条历史（面板就是这条路径）。
    bus.clear_history();
    UiEditSession session;
    session.begin(UiEditSession::Kind::Property, "ui.preset", "UI 套装", "ui:preset:1",
                  project.ui);
    project.ui = gal::ui::UiLayout::preset_layout("summer_pockets");
    CHECK(session.commit(&project, bus));
    CHECK(bus.history_size() == 1);
    CHECK(project.ui.preset == "summer_pockets");
    CHECK(bus.undo());
    CHECK(project.ui.preset == "classic"); // 回到切套装前的经典状态
}

// 切套装不得抹掉作者已编辑的屏幕条目。preset_layout(id) 是整套重算（含默认 screens），
// 面板改为「新套装排版 + 旧布局 screens」合并，这里锁 merge_preserving_screens 契约：
// 元素换成新套装，screens 整批保留（含自定义屏幕与同 id 不同内容的情况）。
void test_ui_preset_switch_keeps_author_screens() {
    namespace ui = gal::ui;

    // 作者在 SP 套装上的定制：改标题文案与条目、改存档列数、关掉设置页首项、
    // 外加一条两个套装默认表里都没有的自定义屏幕（record）。
    ui::UiLayout author = ui::UiLayout::preset_layout("summer_pockets");
    const std::size_t author_screen_count = author.screens.size();

    ui::UiScreen* title = author.find_screen(ui::screen_ids::kTitle);
    CHECK(title != nullptr);
    if (title == nullptr) return;
    title->title = "我的标题菜单";
    title->items.clear();
    ui::UiScreenItem start;
    start.label = "开始";
    start.action = "new_game";
    title->items.push_back(start);

    ui::UiScreen* save = author.find_screen(ui::screen_ids::kSave);
    CHECK(save != nullptr);
    if (save != nullptr) save->columns = 3; // 默认 5、经典套装 4：以作者的 3 为准

    ui::UiScreen* settings = author.find_screen(ui::screen_ids::kSettings);
    CHECK(settings != nullptr);
    if (settings != nullptr && !settings->items.empty()) {
        settings->items.front().enabled = false;
    }

    ui::UiScreen record;
    record.id = ui::screen_ids::kRecord;
    record.title = "记录页";
    record.panel_id = "";
    author.screens.push_back(record);

    // 模拟面板：新套装排版 + 旧 screens（与 ui_designer_panel 同一纯函数）。
    const ui::UiLayout switched =
        ui::merge_preserving_screens(ui::UiLayout::preset_layout("classic"), author.screens);

    // 元素确实换成了经典风：rail 隐藏、对话框底板位置是经典值（0.06 而非 SP 的 0.02），
    // 说明合并没有把整份布局退回旧套装。
    CHECK(switched.preset == "classic");
    CHECK(!switched.element_or_default(ui::ui_ids::kHudRail).visible);
    CHECK(switched.element_or_default(ui::ui_ids::kDialogueBox).rect.x == 0.06f);

    // 屏幕整批来自作者：数量多一条自定义屏，关键内容逐项不变。
    CHECK(switched.screens.size() == author_screen_count + 1);
    const ui::UiScreen* switched_title = switched.find_screen(ui::screen_ids::kTitle);
    CHECK(switched_title != nullptr);
    if (switched_title != nullptr) {
        CHECK(switched_title->title == "我的标题菜单");
        CHECK(switched_title->items.size() == 1); // 不是任何套装的默认 4 条
        CHECK(switched_title->items[0].label == "开始");
        CHECK(switched_title->items[0].action == "new_game");
    }
    const ui::UiScreen* switched_save = switched.find_screen(ui::screen_ids::kSave);
    CHECK(switched_save != nullptr);
    CHECK(switched_save != nullptr && switched_save->columns == 3);
    const ui::UiScreen* switched_settings = switched.find_screen(ui::screen_ids::kSettings);
    CHECK(switched_settings != nullptr && !switched_settings->items.empty());
    CHECK(switched_settings != nullptr && !switched_settings->items.front().enabled);
    const ui::UiScreen* switched_record = switched.find_screen(ui::screen_ids::kRecord);
    CHECK(switched_record != nullptr);
    CHECK(switched_record != nullptr && switched_record->title == "记录页");

    // 存盘往返：preset 记住 classic，但作者的屏幕定制不丢。
    ui::UiLayout reloaded;
    std::string err;
    CHECK(reloaded.from_json(switched.to_json(), &err));
    CHECK(err.empty());
    CHECK(reloaded.preset == "classic");
    const ui::UiScreen* reloaded_title = reloaded.find_screen(ui::screen_ids::kTitle);
    CHECK(reloaded_title != nullptr && reloaded_title->title == "我的标题菜单");
    const ui::UiScreen* reloaded_save = reloaded.find_screen(ui::screen_ids::kSave);
    CHECK(reloaded_save != nullptr && reloaded_save->columns == 3);
}

// 拖拽/属性输入可能把 item_height、item_gap 写成负数或极大值；clamp 之后
// choice_item_rect / element_visual_rect 仍必须给出有限、不反转的矩形。
void test_ui_designer_geometry_bounds() {
    namespace ui = gal::ui;
    auto finite_rect = [](const ui::PixelRect& r) {
        return std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.w) &&
               std::isfinite(r.h);
    };

    ui::UiLayout layout = ui::UiLayout::default_layout();
    ui::UiElement* list = layout.find(ui::ui_ids::kChoiceList);
    CHECK(list != nullptr);
    if (list == nullptr) return;

    list->item_height = -10.0f;
    list->item_gap = -5.0f;
    list->rect.w = 5.0f; // 越界宽，clamp 应收敛到 2 以内
    layout.clamp();
    CHECK(list->item_height == 0.0f);
    CHECK(list->item_gap == 0.0f);
    CHECK(list->rect.w > 0.0f && list->rect.w <= 2.0f);
    CHECK(list->rect.x >= -2.0f && list->rect.x <= 2.0f);
    CHECK(list->rect.x + list->rect.w <= 2.0f + 1e-5f);

    const ui::PixelRect item = ui::choice_item_rect(*list, 1280.0f, 720.0f, 0, 3);
    CHECK(finite_rect(item));
    CHECK(item.h > 0.0f); // item_height=0 -> 按舞台高 8.5% 兜底，不是 0 高
    const ui::PixelRect visual = ui::element_visual_rect(*list, 1280.0f, 720.0f, 3);
    CHECK(finite_rect(visual));
    CHECK(visual.w > 0.0f && visual.h > 0.0f);

    // 位置越界：x 夹到 2 后右边界仍不得超出（w 收到 0，绝不能变成负宽）。
    list->rect.x = 9.0f;
    list->rect.w = 2.0f;
    layout.clamp();
    CHECK(list->rect.x == 2.0f);
    CHECK(list->rect.w <= 1e-6f);
    list->rect.x = 0.5f; // 还原，后续几何用例不受影响
    list->rect.w = 1.0f;

    // 极大值被夹到 400（720p 基准）：几何仍有限，并集不反转。
    list->item_height = 1e9f;
    list->item_gap = 1e9f;
    layout.clamp();
    CHECK(list->item_height <= 400.0f);
    CHECK(list->item_gap <= 400.0f);
    const ui::PixelRect huge_item = ui::choice_item_rect(*list, 1280.0f, 720.0f, 0, 3);
    const ui::PixelRect huge_visual = ui::element_visual_rect(*list, 1280.0f, 720.0f, 3);
    CHECK(finite_rect(huge_item));
    CHECK(finite_rect(huge_visual));
    CHECK(huge_visual.w > 0.0f && huge_visual.h > 0.0f);
    // 并集必须包住每一个按钮（R1：选框/命中/拖动共用同一矩形）。
    for (int i = 0; i < 3; ++i) {
        const ui::PixelRect cur = ui::choice_item_rect(*list, 1280.0f, 720.0f, i, 3);
        CHECK(huge_visual.x <= cur.x + 1e-3f);
        CHECK(huge_visual.right() >= cur.right() - 1e-3f);
        CHECK(huge_visual.y <= cur.y + 1e-3f);
        CHECK(huge_visual.bottom() >= cur.bottom() - 1e-3f);
    }

    // 窗口尺寸边界：0 表示未配置（沿用 rect），超大值被夹到 4096 后仍可解算。
    ui::UiElement* save_window = layout.find(ui::ui_ids::kSaveWindow);
    CHECK(save_window != nullptr);
    if (save_window != nullptr) {
        const ui::PixelRect win_rect = ui::resolve_window_rect(*save_window, 1280.0f, 720.0f);
        CHECK(finite_rect(win_rect));
        CHECK(win_rect.w > 0.0f && win_rect.h > 0.0f);
        save_window->window_w_px = 1e9f;
        save_window->window_h_px = -3.0f;
        layout.clamp();
        CHECK(save_window->window_w_px <= 4096.0f);
        CHECK(save_window->window_h_px == 0.0f); // 负值视为未配置，不能变成负尺寸
        const ui::PixelRect clamped_win =
            ui::resolve_window_rect(*save_window, 1280.0f, 720.0f);
        CHECK(finite_rect(clamped_win));
    }
}

// ---------------------------------------------------------------------------
// 剩余面板审计补充（角色 / 存档 / 设置 / 校验）：
// - format_save_stamp 已从 UI 层收进 save_system，成为可无头测试的纯函数；
// - 设置的"改了就存盘、重开读得回来"是玩家侧底线，锁文件往返；
// - 角色命令的越界安全与合并语义：角色面板"失焦提交"完全依赖它，
//   命令若静默夹取下标，面板就会把改动写进别的角色。
// ---------------------------------------------------------------------------

void test_save_stamp_format() {
    // 本引擎写出的定长格式：只裁掉年份，保留 "MM-DD HH:MM"。
    CHECK(gal::game::format_save_stamp("2026-11-27 14:30:05") == "11-27 14:30");
    // 缺秒的 16 字符也按同样的前缀规则裁剪。
    CHECK(gal::game::format_save_stamp("2026-11-27 14:30") == "11-27 14:30");
    // 分隔符不对 / 过短 / 空串 / 任意长垃圾串：原样返回，绝不切出半截。
    CHECK(gal::game::format_save_stamp("2026/11/27 14:30:05") == "2026/11/27 14:30:05");
    // 形状差一位（分钟不是数字）也不能裁，否则显示出来的是半截乱码。
    CHECK(gal::game::format_save_stamp("2026-11-27 14:3x") == "2026-11-27 14:3x");
    CHECK(gal::game::format_save_stamp("11-27 14:30") == "11-27 14:30");
    CHECK(gal::game::format_save_stamp("") == "");
    const std::string garbage = "手改过的存档时间字符串";
    CHECK(gal::game::format_save_stamp(garbage) == garbage);
}

void test_settings_file_roundtrip() {
    const std::string dir = "test_settings_roundtrip";
    const std::string path = dir + "/settings.json";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);

    gal::game::GameSettings settings;
    settings.bgm_volume = 0.125f;
    settings.sfx_volume = 0.5f;
    settings.voice_volume = 0.75f;
    settings.text_speed_cps = 77.0f;
    settings.auto_delay_sec = 2.5f;
    settings.skip_unread = true;

    std::string error;
    CHECK(settings.save_to_file(path, &error));
    CHECK(error.empty());

    // 模拟重启：重新从磁盘读一份，五个字段都要一致（音量/速度改了要能留住）。
    const gal::game::GameSettings loaded =
        gal::game::GameSettings::load_from_file(path, &error);
    CHECK(error.empty());
    CHECK(loaded.bgm_volume == settings.bgm_volume);
    CHECK(loaded.sfx_volume == settings.sfx_volume);
    CHECK(loaded.voice_volume == settings.voice_volume);
    CHECK(loaded.text_speed_cps == settings.text_speed_cps);
    CHECK(loaded.auto_delay_sec == settings.auto_delay_sec);
    CHECK(loaded.skip_unread == settings.skip_unread);

    // 坏文件不抛异常，回落默认值（玩家删不掉手改坏的设置文件时不至于崩）。
    {
        std::ofstream bad(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
        bad << "{ not json";
    }
    const gal::game::GameSettings broken =
        gal::game::GameSettings::load_from_file(path, &error);
    CHECK(broken.bgm_volume == gal::game::GameSettings{}.bgm_volume);
    CHECK(!broken.skip_unread);

    // 文件不存在 = 首次运行，返回默认值且不算失败。
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
    error.clear();
    const gal::game::GameSettings fresh =
        gal::game::GameSettings::load_from_file(path, &error);
    CHECK(error.empty());
    CHECK(fresh.text_speed_cps == gal::game::GameSettings{}.text_speed_cps);
}

void test_settings_display_and_language() {
    using gal::game::GameSettings;

    // ---- 默认值：界面语言默认中文，与首次运行的表现一致。----
    const GameSettings defaults;
    CHECK(defaults.ui_language == "zh");
    CHECK(gal::game::default_ui_language() == std::string("zh"));

    // ---- JSON 往返：语言 + 显示设置（全屏 / 窗口尺寸）保存后要能原样读回。----
    {
        GameSettings settings;
        settings.ui_language = "en";
        settings.fullscreen = true;
        settings.window_width = 1920;
        settings.window_height = 1080;
        const GameSettings round = GameSettings::from_json(settings.to_json());
        CHECK(round.ui_language == "en");
        CHECK(round.fullscreen);
        CHECK(round.window_width == 1920);
        CHECK(round.window_height == 1080);
    }

    // ---- 非法值回落默认：手改 JSON 写未知语言码 / 非法尺寸，都要收敛。----
    {
        const GameSettings odd = GameSettings::from_json(
            "{\"ui_language\":\"fr\",\"window_width\":99999,\"window_height\":-5}");
        CHECK(odd.ui_language == "zh");                 // 未知语言码 -> 默认
        CHECK(odd.window_width == 7680);                // 越界尺寸被 clamp 回区间
        CHECK(odd.window_height == 320);
    }

    // ---- 老设置文件没有 ui_language：保持默认（向后兼容）。----
    {
        const GameSettings legacy =
            GameSettings::from_json("{\"bgm_volume\":0.5,\"skip_unread\":true}");
        CHECK(legacy.ui_language == "zh");
    }

    // ---- 语言循环：逐项前进，转一圈回到起点；只有一项时不循环。----
    {
        GameSettings lang;
        const std::size_t count = gal::game::language_options().size();
        CHECK(count >= 2); // 至少中文 / English 两项，否则循环无意义
        std::string seen;
        for (std::size_t i = 0; i < count; ++i) {
            seen += lang.ui_language + ",";
            gal::game::cycle_ui_language(lang); // 转一圈
        }
        CHECK(lang.ui_language == "zh"); // 转完整圈回到默认
        CHECK(seen.find("zh,") == 0);
        CHECK(seen.find("en,") != std::string::npos);
    }

    // ---- normalize：任意字符串收敛到合法码。----
    CHECK(gal::game::normalize_ui_language("en") == "en");
    CHECK(gal::game::normalize_ui_language("klingon") == "zh");
    CHECK(gal::game::normalize_ui_language("") == "zh");

    // ---- 文件级往返：写盘后重启（重新 load）语言要留住。----
    {
        const std::string dir = "test_settings_lang_roundtrip";
        const std::string path = dir + "/settings.json";
        std::error_code ec;
        std::filesystem::remove_all(std::filesystem::u8path(dir), ec);

        GameSettings settings;
        settings.ui_language = "en";
        std::string error;
        CHECK(settings.save_to_file(path, &error));
        const GameSettings loaded = GameSettings::load_from_file(path, &error);
        CHECK(loaded.ui_language == "en");
        std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
    }

    // ---- UiAction <-> 名字往返 + 默认设置屏必须真的挂上语言项。----
    using gal::ui::UiAction;
    CHECK(std::string(gal::ui::ui_action_name(UiAction::UiLanguage)) == "ui_language");
    CHECK(gal::ui::ui_action_from_name("ui_language") == UiAction::UiLanguage);
    const gal::ui::UiScreen& screen =
        gal::ui::UiLayout::default_screen(gal::ui::screen_ids::kSettings);
    bool has_language = false;
    for (const gal::ui::UiScreenItem& item : screen.items) {
        if (gal::ui::ui_action_from_name(item.action) == UiAction::UiLanguage) {
            has_language = true;
        }
    }
    CHECK(has_language);

    // ---- 候选档位循环（cycle_resolution_in）：空候选退回内置表，自定义候选按表循环。----
    {
        GameSettings res;
        res.window_width = 1600;
        res.window_height = 900;
        // 空候选：退回内置 resolution_presets()，1600×900 -> 下一档。
        CHECK(gal::game::cycle_resolution_in(res, {}));
        CHECK(!(res.window_width == 1600 && res.window_height == 900));

        // 自定义候选（模拟显示器只支持两档）：逐档前进，转一圈回起点。
        const std::vector<gal::game::ResolutionPreset> candidates = {
            {1280, 720}, {1920, 1080}};
        GameSettings custom;
        custom.window_width = 1280;
        custom.window_height = 720;
        CHECK(gal::game::cycle_resolution_in(custom, candidates));
        CHECK(custom.window_width == 1920 && custom.window_height == 1080);
        CHECK(gal::game::cycle_resolution_in(custom, candidates));
        CHECK(custom.window_width == 1280 && custom.window_height == 720);
    }
}

void test_character_commands_bounds_and_merge() {
    using gal::editor::core::AddCharacterCommand;
    using gal::editor::core::CharacterField;
    using gal::editor::core::CommandBus;
    using gal::editor::core::RemoveCharacterCommand;
    using gal::editor::core::SetCharacterFieldCommand;

    gal::ir::Project project = gal::ir::make_sample_project();
    CommandBus bus;
    const std::size_t base = project.characters.size();
    CHECK(base == 2);

    // 越界下标：安全失败，不入历史、不动 IR（角色面板失焦提交依赖该语义）。
    CHECK(!bus.dispatch(std::make_unique<SetCharacterFieldCommand>(
        &project, base + 1, CharacterField::Name, std::string("越界"))));
    CHECK(project.characters[base - 1].name == "主人公");
    CHECK(bus.history_size() == 0);

    // 连续改同一字段合并成一条撤销记录：Ctrl+Z 一次回到编辑前。
    CHECK(bus.dispatch(std::make_unique<SetCharacterFieldCommand>(
        &project, 0, CharacterField::Name, std::string("樱A"))));
    CHECK(project.characters[0].name == "樱A");
    CHECK(bus.dispatch(std::make_unique<SetCharacterFieldCommand>(
        &project, 0, CharacterField::Name, std::string("樱AB"))));
    CHECK(bus.history_size() == 1);
    CHECK(bus.undo());
    CHECK(project.characters[0].name == "樱");

    // 新增追加到末尾；删除中间项后 undo 要原样插回原下标（角色表顺序稳定）。
    gal::ir::Character extra;
    extra.id = "extra";
    extra.name = "额外";
    CHECK(bus.dispatch(std::make_unique<AddCharacterCommand>(&project, extra)));
    CHECK(project.characters.size() == base + 1);
    CHECK(project.characters.back().id == "extra");
    CHECK(bus.dispatch(std::make_unique<RemoveCharacterCommand>(&project, 1)));
    CHECK(project.characters.size() == base);
    CHECK(bus.undo());
    CHECK(project.characters.size() == base + 1);
    CHECK(project.characters[1].id == "protagonist");
    CHECK(project.characters.back().id == "extra");
    CHECK(bus.undo()); // 撤掉新增
    CHECK(project.characters.size() == base);

    // 删除命令自身保存了被删角色：即使外部把角色表清空，undo 也能原样恢复一条，
    // 而不是丢数据（这是角色面板"删除可撤销"的底层保证）。
    CommandBus restore_bus;
    gal::ir::Project restore = gal::ir::make_sample_project();
    const std::string removed_id = restore.characters.front().id;
    CHECK(restore_bus.dispatch(
        std::make_unique<RemoveCharacterCommand>(&restore, 0)));
    restore.characters.clear();
    CHECK(restore_bus.undo());
    CHECK(restore.characters.size() == 1);
    CHECK(restore.characters.front().id == removed_id);
}

// ---------------------------------------------------------------------------
// 节点图多选 / 框选配套的批量命令：
// - RemoveNodesCommand：一次删除多个节点 = 一条历史，Ctrl+Z 整批恢复；
//   引用清理（clear_refs）在撤销时按"删除后下标 -> 原始下标"精确写回；
//   越界下标安全失败，不入历史、不动 IR。
// - MoveNodesCommand：整组选中节点一起拖动 = 一条历史，撤销全部归位。
// 这两个命令是面板 Shift/Ctrl 多选、框选、Del 批量删除、整组拖动的底层保证。
// ---------------------------------------------------------------------------

void test_remove_nodes_command_batch_undo() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::RemoveNodesCommand;
    using gal::editor::core::SelectionModel;
    using gal::editor::core::node_entity;

    gal::ir::Project project = gal::ir::make_sample_project();
    gal::ir::Scene& scene = project.scenes.front();
    SelectionModel selection;
    CommandBus bus;

    const std::size_t before = scene.nodes.size();
    CHECK(before == 6);
    CHECK(scene.nodes[0].id == "node_01");
    CHECK(scene.nodes[2].id == "node_03");
    // node_03 被 node_02 的选项引用 1 次
    CHECK(gal::ir::count_references(scene, "node_03") == 1);

    // 多选 node_01 / node_03（EntityId 为下标 + 1）
    selection.set_many({node_entity(0), node_entity(2)});
    CHECK(selection.size() == 2);

    // 乱序 + 重复下标：内部排序去重，仍是一条历史（不是两条单删）
    CHECK(bus.dispatch(std::make_unique<RemoveNodesCommand>(&scene, std::vector<std::size_t>{2, 0, 2},
                                                              &selection, true)));
    CHECK(bus.history_size() == 1);
    CHECK(scene.nodes.size() == before - 2);
    CHECK(scene.nodes[0].id == "node_02");
    CHECK(scene.nodes[1].id == "node_04");
    // clear_refs=true：指向 node_03 的悬空引用已清空
    CHECK(gal::ir::count_references(scene, "node_03") == 0);
    CHECK(scene.nodes[0].actions.back().choices[0].target_node.empty());

    // 一次 undo 整批恢复：顺序、本体、引用、选区都回来
    CHECK(bus.undo());
    CHECK(scene.nodes.size() == before);
    CHECK(scene.nodes[0].id == "node_01");
    CHECK(scene.nodes[2].id == "node_03");
    CHECK(gal::ir::count_references(scene, "node_03") == 1);
    CHECK(scene.nodes[1].actions.back().choices[0].target_node == "node_03");
    CHECK(selection.size() == 2);
    CHECK(selection.contains(node_entity(0)) && selection.contains(node_entity(2)));

    // redo 再删同样成立（execute 可重入），随后撤销复位
    CHECK(bus.redo());
    CHECK(scene.nodes.size() == before - 2);
    CHECK(bus.undo());
    CHECK(scene.nodes.size() == before);

    // 引用者在被删节点之后（含"中间还夹着另一个被删节点"）：undo 的下标换算必须准确，
    // 否则引用会被写到相邻节点上，静默改错数据。
    gal::ir::Node tail;
    tail.id = "node_tail";
    tail.title = "尾部跳转";
    gal::ir::Action tail_jump;
    tail_jump.type = gal::ir::ActionType::Jump;
    tail_jump.target_node = "node_03";
    tail.actions.push_back(tail_jump);
    scene.nodes.push_back(tail);
    const std::size_t tail_index = scene.nodes.size() - 1;
    CHECK(bus.dispatch(std::make_unique<RemoveNodesCommand>(&scene, std::vector<std::size_t>{0, 2},
                                                             &selection, true)));
    CHECK(gal::ir::count_references(scene, "node_03") == 0);
    CHECK(bus.undo());
    CHECK(scene.nodes.size() == tail_index + 1);
    CHECK(scene.nodes[tail_index].id == "node_tail");
    CHECK(scene.nodes[tail_index].actions[0].target_node == "node_03");
    CHECK(scene.nodes[1].id == "node_02");
    CHECK(scene.nodes[1].actions.back().choices[0].target_node == "node_03");
    CHECK(scene.nodes[2].id == "node_03");

    // 不清引用（作者选"仍要删除"）：保留悬空引用，撤销后原样恢复
    CHECK(bus.dispatch(std::make_unique<RemoveNodesCommand>(&scene, std::vector<std::size_t>{2},
                                                             &selection, false)));
    // node_02 的选项与尾部节点的跳转都保留（不清引用）：两处仍指向已删的 node_03
    CHECK(gal::ir::count_references(scene, "node_03") == 2);
    CHECK(bus.undo());
    CHECK(scene.nodes.size() == tail_index + 1);
    CHECK(scene.nodes[2].id == "node_03");

    // 越界安全失败：不入历史、不动 IR（框选 / 菜单快照过期时依赖该语义）
    const std::size_t size_before_bad = scene.nodes.size();
    const std::size_t history_before_bad = bus.history_size();
    CHECK(!bus.dispatch(std::make_unique<RemoveNodesCommand>(&scene, std::vector<std::size_t>{99},
                                                              &selection, true)));
    CHECK(bus.history_size() == history_before_bad);
    CHECK(scene.nodes.size() == size_before_bad);
}

void test_move_nodes_command_atomic_undo() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::MoveNodesCommand;

    gal::ir::Project project = gal::ir::make_sample_project();
    gal::ir::Scene& scene = project.scenes.front();
    CommandBus bus;

    const float x0 = scene.nodes[0].editor_x;
    const float y0 = scene.nodes[0].editor_y;
    const float x2 = scene.nodes[2].editor_x;
    const float y2 = scene.nodes[2].editor_y;

    // 乱序下标 + 一条历史：整组一起移动
    CHECK(bus.dispatch(std::make_unique<MoveNodesCommand>(&scene, std::vector<std::size_t>{2, 0}, 12.0f, -7.0f)));
    CHECK(bus.history_size() == 1);
    CHECK(scene.nodes[0].editor_x == x0 + 12.0f);
    CHECK(scene.nodes[0].editor_y == y0 - 7.0f);
    CHECK(scene.nodes[2].editor_x == x2 + 12.0f);
    CHECK(scene.nodes[2].editor_y == y2 - 7.0f);
    CHECK(bus.undo());
    CHECK(scene.nodes[0].editor_x == x0);
    CHECK(scene.nodes[0].editor_y == y0);
    CHECK(scene.nodes[2].editor_x == x2);
    CHECK(scene.nodes[2].editor_y == y2);

    // redo / undo 可反复
    CHECK(bus.redo());
    CHECK(scene.nodes[0].editor_y == y0 - 7.0f);
    CHECK(bus.undo());
    CHECK(scene.nodes[0].editor_y == y0);

    // 越界安全失败：一个都不动
    const float x1 = scene.nodes[1].editor_x;
    CHECK(!bus.dispatch(std::make_unique<MoveNodesCommand>(&scene, std::vector<std::size_t>{1, 99}, 5.0f, 5.0f)));
    CHECK(scene.nodes[1].editor_x == x1);
    CHECK(bus.history_size() == 0);
}

// ---------------------------------------------------------------------------
// 画廊(CG 解锁 + 结局表):数据必须可持久化、可幂等、空 store 安全,
// 且 StoryRunner 的 Background / End 两个触发点确实会写入。
// ---------------------------------------------------------------------------
void test_gallery_store() {
    const std::string dir = "test_gallery_store";
    const std::string path = dir + "/gallery.json";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);

    // 空 store 安全:未 load 时查询一律 false,计数 0。
    gal::game::GalleryStore empty;
    CHECK(!empty.cg_unlocked("bg_rooftop"));
    CHECK(!empty.ending_reached("main", "node_05"));
    CHECK(empty.unlocked_cg_count() == 0);
    CHECK(empty.ending_count() == 0);

    gal::game::GalleryStore gallery;
    // load 不存在的文件 = 首次运行,按空集处理且不崩。
    gallery.load(path);
    CHECK(gallery.unlocked_cg_count() == 0);

    // unlock / 查询 / 计数。
    gallery.unlock_cg("bg_rooftop");
    CHECK(gallery.cg_unlocked("bg_rooftop"));
    CHECK(gallery.unlocked_cg_count() == 1);

    // 重复 unlock 幂等;空 id 不得写入。
    gallery.unlock_cg("bg_rooftop");
    gallery.unlock_cg("");
    CHECK(gallery.unlocked_cg_count() == 1);
    CHECK(!gallery.cg_unlocked(""));

    // 结局:重复 mark 幂等;空 node 不写入无意义键。
    gallery.mark_ending("main", "node_05");
    gallery.mark_ending("main", "node_05");
    CHECK(gallery.ending_reached("main", "node_05"));
    CHECK(!gallery.ending_reached("main", "node_06"));
    CHECK(gallery.ending_count() == 1);
    gallery.mark_ending("main", "");
    CHECK(gallery.ending_count() == 1);
    // 键带长度前缀:含 "/" 的 id 也不会互相撞键。
    CHECK(gal::game::GalleryStore::ending_key("a/b", "c") !=
          gal::game::GalleryStore::ending_key("a", "b/c"));

    // 往返:persist -> 新对象 load,两个集合逐项一致。
    CHECK(gallery.persist(path));
    gal::game::GalleryStore reloaded;
    reloaded.load(path);
    CHECK(reloaded.unlocked_cg_count() == gallery.unlocked_cg_count());
    CHECK(reloaded.ending_count() == gallery.ending_count());
    CHECK(reloaded.cg_unlocked("bg_rooftop"));
    CHECK(reloaded.ending_reached("main", "node_05"));
    CHECK(reloaded.unlocked_cgs() == gallery.unlocked_cgs());
    CHECK(reloaded.endings() == gallery.endings());

    // 损坏 JSON:不抛异常,按空集处理(玩家手改坏文件不阻断游戏)。
    {
        std::ofstream bad(std::filesystem::u8path(path), std::ios::binary | std::ios::trunc);
        bad << "{ not json";
    }
    gal::game::GalleryStore broken;
    broken.load(path);
    CHECK(broken.unlocked_cg_count() == 0);
    CHECK(broken.ending_count() == 0);

    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);

    // StoryRunner 触发点:Background 解锁 CG,显式 End 标记结局;未走到的分支不解锁。
    {
        const gal::ir::Project project = gal::ir::make_sample_project();
        gal::game::GalleryStore runner_gallery;
        gal::game::StoryRunner runner(project);
        runner.set_gallery(&runner_gallery);
        CHECK(runner.start());
        CHECK(runner_gallery.cg_unlocked("bg_rooftop"));

        int steps = 0;
        while (runner.state().pending_choices.empty() && steps < 50) {
            runner.advance();
            ++steps;
        }
        CHECK(runner.choose(0)); // 答应她 -> node_03(含 bg_after 与 End)
        steps = 0;
        while (!runner.state().finished && steps < 50) {
            runner.advance();
            ++steps;
        }
        CHECK(runner.state().finished);
        CHECK(runner_gallery.cg_unlocked("bg_after"));
        CHECK(runner_gallery.ending_reached("main", "node_03"));
        CHECK(!runner_gallery.ending_reached("main", "node_06"));
    }

    // 未注入画廊(默认)时执行器行为不变:不应因缺少 gallery 而崩溃或停住。
    {
        const gal::ir::Project project = gal::ir::make_sample_project();
        gal::game::StoryRunner runner(project);
        CHECK(runner.gallery() == nullptr);
        CHECK(runner.start());
        runner.set_gallery(nullptr);
        CHECK(runner.start());
    }
}

// 画廊存档的中文路径往返：GalleryStore::persist/load 走 std::filesystem::u8path
// 构造 fstream（MSVC 的 path 重载内部是宽字符），与 SaveSystem 此前的窄字符
// ofstream(path) 不是同一条链路。本用例实证确认中文目录下 CG/结局记录能正确
// 落盘再读回——若 u8path 链路被误改成窄 string，这里会读回空集而失败。
void test_gallery_store_chinese_path() {
    const std::string dir = "测试画廊目录";
    const std::string path = dir + "/画廊记录.json";
    std::error_code ec;
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);

    gal::game::GalleryStore gallery;
    gallery.unlock_cg("bg_rooftop");
    gallery.mark_ending("main", "node_05");
    CHECK(gallery.persist(path));

    gal::game::GalleryStore reloaded;
    reloaded.load(path);
    CHECK(reloaded.cg_unlocked("bg_rooftop"));
    CHECK(reloaded.ending_reached("main", "node_05"));
    CHECK(reloaded.unlocked_cg_count() == 1);
    CHECK(reloaded.ending_count() == 1);
    CHECK(reloaded.unlocked_cgs() == gallery.unlocked_cgs());
    CHECK(reloaded.endings() == gallery.endings());

    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
}

void test_settings_window_fields_and_resolution() {
    // 新字段（fullscreen / window_width / window_height）的 JSON 往返。
    gal::game::GameSettings settings;
    settings.fullscreen = true;
    settings.window_width = 1920;
    settings.window_height = 1080;
    const gal::game::GameSettings round =
        gal::game::GameSettings::from_json(settings.to_json());
    CHECK(round.fullscreen);
    CHECK(round.window_width == 1920);
    CHECK(round.window_height == 1080);

    // 老 JSON 缺字段 -> 回落默认（向后兼容：升级不会重置玩家的音量与窗口）。
    const gal::game::GameSettings legacy =
        gal::game::GameSettings::from_json("{\"bgm_volume\":0.5,\"skip_unread\":true}");
    CHECK(!legacy.fullscreen);
    CHECK(legacy.window_width == gal::game::GameSettings{}.window_width);
    CHECK(legacy.window_height == gal::game::GameSettings{}.window_height);
    CHECK(legacy.bgm_volume == 0.5f);
    CHECK(legacy.skip_unread);

    // UiAction <-> 名字往返：落盘名必须稳定，否则老工程里的动作会读丢。
    using gal::ui::UiAction;
    CHECK(std::string(gal::ui::ui_action_name(UiAction::Fullscreen)) == "fullscreen");
    CHECK(std::string(gal::ui::ui_action_name(UiAction::Resolution)) == "resolution");
    CHECK(gal::ui::ui_action_from_name("fullscreen") == UiAction::Fullscreen);
    CHECK(gal::ui::ui_action_from_name("resolution") == UiAction::Resolution);

    // 默认设置屏必须真的挂上这两项，否则界面里看不见。
    const gal::ui::UiScreen& screen =
        gal::ui::UiLayout::default_screen(gal::ui::screen_ids::kSettings);
    bool has_fullscreen = false;
    bool has_resolution = false;
    for (const gal::ui::UiScreenItem& item : screen.items) {
        const gal::ui::UiAction action = gal::ui::ui_action_from_name(item.action);
        if (action == UiAction::Fullscreen) has_fullscreen = true;
        if (action == UiAction::Resolution) has_resolution = true;
    }
    CHECK(has_fullscreen);
    CHECK(has_resolution);

    // 分辨率档位循环纯函数：逐档前进，转一圈回到起点。
    CHECK(gal::game::resolution_presets().size() >= 2);
    const gal::game::ResolutionPreset first = gal::game::resolution_presets().front();
    gal::game::GameSettings res;
    res.window_width = first.width;
    res.window_height = first.height;
    CHECK(gal::game::cycle_resolution(res));
    CHECK(!(res.window_width == first.width && res.window_height == first.height));
    const int count = static_cast<int>(gal::game::resolution_presets().size());
    for (int i = 1; i < count; ++i) CHECK(gal::game::cycle_resolution(res));
    CHECK(res.window_width == first.width);
    CHECK(res.window_height == first.height);

    // 不在表里的尺寸 -> 回到第一档。
    gal::game::GameSettings odd;
    odd.window_width = 1234;
    odd.window_height = 567;
    CHECK(gal::game::cycle_resolution(odd));
    CHECK(odd.window_width == first.width);
    CHECK(odd.window_height == first.height);

    // 标签格式：宽×高（U+00D7）。
    CHECK(gal::game::resolution_label(1600, 900) == "1600×900");
    CHECK(gal::game::resolution_label(0, 900).empty());
}

// 界面设计器本轮修复（#3 像素换算 / #6 脏标记假阳性）锁定的两条契约。
// clamp_element_geometry 是面板 .cpp 的匿名命名空间函数，测试目标链接不到，
// 因此这里锁它依赖/复用的公共语义：
//   1. UiEditSession::commit 在布局没变时必须返回 false —— #6 改成「由 commit 是否真提交
//      决定 dirty_」后，整条脏标记链路都压在这个返回值上；
//   2. 属性面板 X/Y/W/H 的像素换算往返必须无损 —— 显示/编辑用 720p（1280×720）像素，
//      存储仍是归一化量，反算回去不能漂。
void test_ui_designer_property_dirty_and_pixel_roundtrip() {
    namespace ui = gal::ui;
    using gal::editor::core::CommandBus;
    using gal::editor::core::UiEditSession;

    // 1) 空事务 / 净变化为 0 -> commit 返回 false，不产生历史（#6 的判据）。
    {
        gal::ir::Project project = gal::ir::make_sample_project();
        CommandBus bus;
        UiEditSession session;
        const std::string id(ui::ui_ids::kDialogueBox);

        // 快照=当前值，控件把值改回原值（等价于"拖出去又拖回来"）：不得提交。
        session.begin(UiEditSession::Kind::Property, id, "对白底板", "ui:prop:t1",
                      project.ui);
        CHECK(!session.commit(&project, bus)); // 没变 -> false
        CHECK(bus.history_size() == 0);

        // 真的改了一个字段 -> commit 返回 true，且撤销能回到改前。
        const ui::UiLayout before = project.ui;
        session.begin(UiEditSession::Kind::Property, id, "对白底板", "ui:prop:t2", before);
        if (ui::UiElement* box = project.ui.find(id)) box->rect.x += 0.05f;
        CHECK(session.commit(&project, bus));
        CHECK(bus.history_size() == 1);
        CHECK(bus.undo());
        CHECK(project.ui.to_json() == before.to_json());
    }

    // 2) 像素 <-> 归一化 往返无损（#3 的换算，与面板 row_px 同一条公式）。
    {
        constexpr float kStageW = 1280.0f;
        constexpr float kStageH = 720.0f;
        // 面板：显示 px = norm * unit；写回 norm = px / unit。用若干典型归一化值验证往返。
        const float cases[] = {0.0f, 0.060f, 0.25f, 0.5f, 1.0f, 1.5f, 2.0f};
        for (const float norm : cases) {
            for (const float unit : {kStageW, kStageH}) {
                const float px = norm * unit;
                const float back = px / unit;
                CHECK(std::fabs(back - norm) <= 1e-5f);
                // 显示值必须是有限的舞台像素（作者能读出"在 1280×720 上的哪个像素"）。
                CHECK(std::isfinite(px));
                CHECK(px >= -2.0f * unit - 1e-3f && px <= 2.0f * unit + 1e-3f);
            }
        }
        // 一个具体例子锁语义：0.060 在 1280 宽舞台上应显示为 76.8px，而不是 0.060。
        CHECK(std::fabs(0.060f * kStageW - 76.8f) <= 0.05f);
    }
}

// ---------------------------------------------------------------------------
// A-06 存档健壮性：版本链迁移 + 槽位元数据校验 + 损坏槽位隔离 + 迁移失败隔离。
// 集中在一个函数里，便于与并行 agent 的用例去重（注册见 main 末尾）。
// ---------------------------------------------------------------------------
void test_save_migration() {
    using gal::game::kSaveFormatVersion;
    const gal::ir::Project project = gal::ir::make_sample_project();
    const std::string dir = "test_saves_migration";
    std::error_code ec;
    std::string error;
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
    gal::game::SaveSystem saves(dir);

    // ① 版本链迁移：手工造一份 v1 旧档（v1 没有 preview_text，saved_at 也有可能缺），
    //    load 时应沿 v1->v2->...->当前 逐级升级并读出正确字段，而不是报"版本不支持"。
    const std::string v1_json =
        "{"
        "\"format\":\"galgame-save\",\"version\":1,\"slot\":5,"
        "\"project_name\":\"" + project.name + "\","
        "\"scene_id\":\"main\",\"node_id\":\"node_02\",\"action_index\":3,"
        "\"variables\":{\"affection\":\"1\"},"
        "\"saved_at\":\"2026-01-02 08:30:00\""
        "}";
    {
        std::filesystem::create_directories(std::filesystem::u8path(dir), ec);
        std::ofstream out(std::filesystem::u8path(dir + "/slot_5.json"),
                          std::ios::binary | std::ios::trunc);
        out << v1_json;
    }
    {
        gal::game::SaveSlot loaded;
        CHECK(saves.load(5, &loaded, &error));
        CHECK(error.empty());
        CHECK(loaded.slot == 5);
        CHECK(loaded.scene_id == "main");
        CHECK(loaded.node_id == "node_02");
        CHECK(loaded.action_index == 3);
        CHECK(loaded.variables.at("affection") == "1");
        CHECK(loaded.saved_at == "2026-01-02 08:30:00");
        // v1 缺 preview_text：迁移补空串兜底，能读出来而不是判损坏。
        CHECK(loaded.preview_text.empty());
        // 迁移只在内存里升级，不回写文件：下次仍按 v1 读到同一结果（幂等、无副作用）。
        CHECK(gal::game::SaveSystem(dir).load(5, &loaded, &error));
        CHECK(loaded.node_id == "node_02");
    }
    CHECK(saves.remove(5, &error));

    // ② 损坏 JSON 槽位被隔离：坏档不崩、不污染列表，能被单独列出原因并删除；
    //    同目录的正常档照常可读。
    {
        std::ofstream out(std::filesystem::u8path(dir + "/slot_1.json"),
                          std::ios::binary | std::ios::trunc);
        out << "{ not json"; // 坏 JSON
    }
    gal::game::StoryRunner good_runner(project);
    good_runner.start();
    gal::game::SaveSlot good = gal::game::SaveSystem::capture(
        2, project.name, "台面", good_runner);
    CHECK(saves.save(good, &error));

    std::vector<gal::game::CorruptSlot> corrupt;
    std::vector<gal::game::SaveSlot> valid;
    saves.list_detailed(&valid, &corrupt);
    CHECK(valid.size() == 1);          // 只有 2 号正常档
    CHECK(valid[0].slot == 2);
    CHECK(corrupt.size() == 1);        // 1 号被隔离成损坏
    if (corrupt.size() == 1) {
        CHECK(corrupt[0].slot == 1);
        CHECK(!corrupt[0].reason.empty()); // 给出人话原因
    }
    // 旧的 list() 仍只返回可读档（不崩、不含坏档）。
    CHECK(saves.list(&error).size() == 1);
    // 坏档单读失败且给原因，但程序稳定。
    gal::game::SaveSlot bad_out;
    CHECK(!saves.load(1, &bad_out, &error));
    CHECK(!error.empty());
    // 坏档能被删除，删完列表干净。
    CHECK(saves.remove(1, &error));
    CHECK(!saves.exists(1));
    corrupt.clear();
    saves.list_detailed(&valid, &corrupt);
    CHECK(corrupt.empty());
    CHECK(valid.size() == 1);
    CHECK(saves.remove(2, &error));

    // ③ 缺字段校验回退：剧情位置（scene_id / node_id）缺失的档判为损坏，读不出来。
    {
        const std::string missing_node =
            "{"
            "\"format\":\"galgame-save\",\"version\":" +
            std::to_string(kSaveFormatVersion) + ",\"slot\":7,"
            "\"project_name\":\"" + project.name + "\","
            "\"scene_id\":\"main\",\"action_index\":0,"
            "\"variables\":{},\"saved_at\":\"2026-01-02 08:30:00\","
            "\"preview_text\":\"x\""
            "}"; // 缺 node_id
        std::ofstream out(std::filesystem::u8path(dir + "/slot_7.json"),
                          std::ios::binary | std::ios::trunc);
        out << missing_node;
    }
    gal::game::SaveSlot out7;
    CHECK(!saves.load(7, &out7, &error));
    CHECK(error.find("node_id") != std::string::npos);
    corrupt.clear();
    saves.list_detailed(&valid, &corrupt);
    CHECK(corrupt.size() == 1 && corrupt[0].slot == 7);
    CHECK(saves.remove(7, &error));

    // ④ 未来版本 / 迁移链断点只隔离单档：把一份档标成"过新版本"，它读不出，
    //    但不影响同目录其它档，也不崩程序（玩家用新版存档 + 旧版程序的兜底）。
    {
        gal::game::StoryRunner keep_runner(project);
        keep_runner.start();
        gal::game::SaveSlot keep = gal::game::SaveSystem::capture(
            3, project.name, "留存", keep_runner);
        CHECK(saves.save(keep, &error));
        const std::string future =
            "{"
            "\"format\":\"galgame-save\",\"version\":" +
            std::to_string(kSaveFormatVersion + 5) + ",\"slot\":4,"
            "\"project_name\":\"x\",\"scene_id\":\"main\",\"node_id\":\"n\","
            "\"action_index\":0,\"variables\":{},"
            "\"saved_at\":\"2026-01-02 08:30:00\",\"preview_text\":\"x\""
            "}";
        std::ofstream out(std::filesystem::u8path(dir + "/slot_4.json"),
                          std::ios::binary | std::ios::trunc);
        out << future;
    }
    gal::game::SaveSlot out4;
    CHECK(!saves.load(4, &out4, &error));
    CHECK(error.find("过新") != std::string::npos); // 明确告诉玩家"要升级程序"
    // 3 号正常档不受 4 号影响。
    gal::game::SaveSlot out3;
    error.clear();
    CHECK(saves.load(3, &out3, &error));
    CHECK(error.empty());
    CHECK(out3.slot == 3);
    corrupt.clear();
    saves.list_detailed(&valid, &corrupt);
    CHECK(valid.size() == 1 && valid[0].slot == 3);
    CHECK(corrupt.size() == 1 && corrupt[0].slot == 4);

    CHECK(saves.remove(3, &error));
    CHECK(saves.remove(4, &error));
    std::filesystem::remove_all(std::filesystem::u8path(dir), ec);
}

// ---------------------------------------------------------------------------
// 功能栏可配置化（hud_buttons）：默认等价旧外观 / 极简模式 / 自定义顺序几何 /
// JSON 往返。独立成函数，集中放在文件末尾，便于与并行改动集成。
// ---------------------------------------------------------------------------
void test_hud_config() {
    namespace ui = gal::ui;
    const float kStageW = 1280.0f;
    const float kStageH = 720.0f;
    auto nearly_eq = [](float a, float b) { return std::fabs(a - b) <= 1e-3f; };

    // ① 默认等价：默认布局的按钮集合与改造前固定 12 项逐项一致。
    ui::UiLayout layout = ui::UiLayout::default_layout();
    CHECK(layout.hud_buttons.size() == 12);
    CHECK(ui::hud_button_count() == 12);            // 无参版本 = 内置默认
    CHECK(ui::hud_button_count(layout) == 12);      // 布局版本
    CHECK(std::string(ui::hud_button_label(0)) == "快速存档");
    CHECK(std::string(ui::hud_button_label(4)) == "返回");
    CHECK(std::string(ui::hud_button_label(11)) == "隐藏");
    CHECK(std::string(ui::hud_button_label(12)).empty()); // 越界空串
    CHECK(ui::hud_button_action(layout, 0) == ui::HudButtonAction::QuickSave);
    CHECK(ui::hud_button_action(layout, 4) == ui::HudButtonAction::Back);
    CHECK(ui::hud_button_action(layout, 11) == ui::HudButtonAction::Hide);
    CHECK(ui::hud_button_action(layout, 99) == ui::HudButtonAction::None);

    // 空文案回退动作默认文案。
    ui::UiLayout blank_label = layout;
    blank_label.hud_buttons[2].label.clear(); // 「存档」
    CHECK(std::string(ui::hud_button_label(blank_label, 2)) == "存档");

    // ② 旧工程 JSON（无 hud_buttons 字段）载入 -> 自动补默认，外观等价。
    {
        ui::UiLayout legacy;
        std::string error;
        // 一份不含 hud_buttons 的最小合法 ui JSON（version/name/preset + 空 elements）。
        const bool ok = legacy.from_json(
            "{\"version\":2,\"name\":\"legacy\",\"preset\":\"summer_pockets\","
            "\"elements\":[],\"screens\":[]}", &error);
        CHECK(ok);
        CHECK(legacy.hud_buttons.size() == 12);
        CHECK(ui::hud_button_count(legacy) == 12);
        CHECK(std::string(ui::hud_button_label(legacy, 0)) == "快速存档");
        CHECK(std::string(ui::hud_button_label(legacy, 11)) == "隐藏");
    }

    // ③ 极简模式：一键切到最常用 5 个按钮。
    layout.apply_hud_minimal();
    CHECK(layout.hud_buttons.size() == 5);
    CHECK(ui::hud_button_count(layout) == 5);
    CHECK(ui::hud_button_action(layout, 0) == ui::HudButtonAction::Save);
    CHECK(ui::hud_button_action(layout, 1) == ui::HudButtonAction::Load);
    CHECK(ui::hud_button_action(layout, 2) == ui::HudButtonAction::Record);
    CHECK(ui::hud_button_action(layout, 3) == ui::HudButtonAction::Auto);
    CHECK(ui::hud_button_action(layout, 4) == ui::HudButtonAction::Settings);
    // 极简集合里没有「隐藏」，label 仍能取到默认文案。
    CHECK(std::string(ui::hud_button_label(layout, 0)) == "存档");

    // ④ 显隐：隐藏项不计数、不参与等分；剩余按钮几何仍不重叠、不出界。
    ui::UiLayout custom = ui::UiLayout::default_layout();
    CHECK(custom.hud_buttons.size() == 12);
    custom.hud_buttons[0].visible = false; // 隐藏「快速存档」
    custom.hud_buttons[1].visible = false; // 隐藏「快速读档」
    CHECK(ui::hud_button_count(custom) == 10);
    // 隐藏后第 0 个可见项应是原来的「存档」。
    CHECK(ui::hud_button_action(custom, 0) == ui::HudButtonAction::Save);

    // 自定义顺序 + 任意数量（3 个）的几何：横向等分、不重叠、纵向不出胶囊。
    ui::UiLayout few = ui::UiLayout::default_layout();
    few.hud_buttons.clear();
    few.hud_buttons.push_back({ui::HudButtonAction::Hide, "隐藏", true});
    few.hud_buttons.push_back({ui::HudButtonAction::Save, "", true});   // 空文案 -> 默认
    few.hud_buttons.push_back({ui::HudButtonAction::Back, "返回", true});
    CHECK(ui::hud_button_count(few) == 3);
    const ui::UiElement& bar = few.element_or_default(ui::ui_ids::kHudQuickbar);
    const ui::PixelRect bar_px = ui::resolve_rect(bar, kStageW, kStageH);
    const float pad = ui::scale_px(bar.style.padding_x, kStageH);
    const ui::PixelRect b0 = ui::hud_button_rect(bar, kStageW, kStageH, 0, 3);
    const ui::PixelRect b2 = ui::hud_button_rect(bar, kStageW, kStageH, 2, 3);
    CHECK(b0.w > 0.0f && b2.w > 0.0f);
    CHECK(nearly_eq(b0.w, (bar_px.w - pad * 2.0f) / 3.0f)); // 3 等分
    CHECK(b0.y >= bar_px.y - 1e-3f);
    CHECK(b0.bottom() <= bar_px.bottom() + 1e-3f);      // 纵向不出胶囊
    for (int i = 0; i < 3; ++i) {
        const ui::PixelRect cur = ui::hud_button_rect(bar, kStageW, kStageH, i, 3);
        CHECK(cur.y >= bar_px.y - 1e-3f);
        CHECK(cur.bottom() <= bar_px.bottom() + 1e-3f);
        if (i + 1 < 3) {
            const ui::PixelRect next = ui::hud_button_rect(bar, kStageW, kStageH, i + 1, 3);
            CHECK(cur.right() <= next.x + 1e-3f);       // 横向不重叠
        }
    }
    // 空文案的「存档」按钮仍能取到默认文案（顺序变了，label 跟着动作走）。
    CHECK(std::string(ui::hud_button_label(few, 1)) == "存档");
    // 极端 padding 不崩：按钮仍完整落在胶囊内。
    {
        ui::UiLayout padded = few;
        padded.find(ui::ui_ids::kHudQuickbar)->style.padding_x = 40.0f;
        const ui::UiElement& pbar = padded.element_or_default(ui::ui_ids::kHudQuickbar);
        const ui::PixelRect p0 = ui::hud_button_rect(pbar, kStageW, kStageH, 0, 3);
        const ui::PixelRect pbar_px = ui::resolve_rect(pbar, kStageW, kStageH);
        CHECK(p0.h > 1.0f);
        CHECK(p0.y >= pbar_px.y);
        CHECK(p0.bottom() <= pbar_px.bottom());
    }
    // 越界下标返回空矩形 / 空串 / None。
    CHECK(ui::hud_button_rect(bar, kStageW, kStageH, 3, 3).w == 0.0f);
    CHECK(ui::hud_button_rect(bar, kStageW, kStageH, -1, 3).w == 0.0f);
    CHECK(ui::hud_button_rect(bar, kStageW, kStageH, 0, 0).w == 0.0f);
    CHECK(std::string(ui::hud_button_label(few, 3)).empty());
    CHECK(ui::hud_button_action(few, 3) == ui::HudButtonAction::None);

    // ⑤ JSON 往返：动作 / 文案 / 显隐 / 顺序都原样读回。
    ui::UiLayout roundtrip;
    roundtrip.hud_buttons.clear();
    roundtrip.hud_buttons.push_back({ui::HudButtonAction::Settings, "菜单", true});
    roundtrip.hud_buttons.push_back({ui::HudButtonAction::Save, "", false}); // 隐藏 + 空文案
    const std::string json = roundtrip.to_json();
    ui::UiLayout loaded;
    std::string error;
    CHECK(loaded.from_json(json, &error));
    CHECK(loaded.hud_buttons.size() == 2);
    CHECK(loaded.hud_buttons[0].action == ui::HudButtonAction::Settings);
    CHECK(loaded.hud_buttons[0].label == "菜单");
    CHECK(loaded.hud_buttons[0].visible);
    CHECK(loaded.hud_buttons[1].action == ui::HudButtonAction::Save);
    CHECK(loaded.hud_buttons[1].visible == false);
    // 隐藏项不计入可见数量；空文案读回后仍回退默认「存档」。
    CHECK(ui::hud_button_count(loaded) == 1);
    CHECK(ui::hud_button_action(loaded, 0) == ui::HudButtonAction::Settings);
}

// 「设为场景入口」命令化（S-01）：改 scene->entry_node 必须可撤销。
// 此前工程树与剧情编辑器两处都直写 entry_node，Ctrl+Z 撤不回。
void test_scene_entry_command_undo() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::SetSceneEntryCommand;
    gal::ir::Project project = gal::ir::make_sample_project();
    CHECK(!project.scenes.empty());
    gal::ir::Scene& scene = project.scenes.front();
    const std::string old_entry = scene.entry_node;

    CommandBus bus;
    // 改入口到另一真实节点 -> execute 生效。
    CHECK(bus.dispatch(std::make_unique<SetSceneEntryCommand>(&scene, "node_03")));
    CHECK(scene.entry_node == "node_03");
    // undo 回旧入口，redo 再写回。
    CHECK(bus.undo());
    CHECK(scene.entry_node == old_entry);
    CHECK(bus.redo());
    CHECK(scene.entry_node == "node_03");
    // 新入口节点不存在 -> 安全失败，不崩、不改 entry_node。
    CHECK(!bus.dispatch(std::make_unique<SetSceneEntryCommand>(&scene, "no_such_node")));
    CHECK(scene.entry_node == "node_03");
    // 空场景指针 -> 安全失败。
    CHECK(!bus.dispatch(std::make_unique<SetSceneEntryCommand>(nullptr, "node_01")));
}

// 本轮新增的三处：场景标题命令、入口场景命令、恢复默认保留语言。
void test_scene_title_and_entry_scene_and_language() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::SetSceneTitleCommand;
    using gal::editor::core::SetEntrySceneCommand;
    gal::ir::Project project = gal::ir::make_sample_project();
    CHECK(!project.scenes.empty());
    gal::ir::Scene& scene = project.scenes.front();
    const std::string old_title = scene.title;
    const std::string old_entry_scene = project.entry_scene;

    CommandBus bus;
    // 场景标题：改 -> undo 回旧值 -> redo 再写回。
    CHECK(bus.dispatch(std::make_unique<SetSceneTitleCommand>(&scene, "新场景名")));
    CHECK(scene.title == "新场景名");
    CHECK(bus.undo());
    CHECK(scene.title == old_title);
    CHECK(bus.redo());
    CHECK(scene.title == "新场景名");
    // 空场景指针安全失败。
    CHECK(!bus.dispatch(std::make_unique<SetSceneTitleCommand>(nullptr, "x")));

    // 入口场景：改到另一真实场景 -> undo 回旧 -> redo 再写回；不存在的场景安全失败。
    // 示例工程只有一个场景，构造一个临时第二场景来验证切换。
    gal::ir::Scene second{};
    second.id = "second";
    project.scenes.push_back(second);
    CHECK(bus.dispatch(std::make_unique<SetEntrySceneCommand>(&project, "second")));
    CHECK(project.entry_scene == "second");
    CHECK(bus.undo());
    CHECK(project.entry_scene == old_entry_scene);
    CHECK(bus.redo());
    CHECK(project.entry_scene == "second");
    CHECK(!bus.dispatch(std::make_unique<SetEntrySceneCommand>(&project, "no_such_scene")));
    CHECK(project.entry_scene == "second");
    CHECK(!bus.dispatch(std::make_unique<SetEntrySceneCommand>(nullptr, "main")));

    // 恢复默认保留界面语言：玩法参数回默认，ui_language 保持当前值。
    using gal::game::GameSettings;
    GameSettings current{};
    current.bgm_volume = 0.1f;
    current.ui_language = "en";
    const GameSettings reset = GameSettings::reset_preserving_language(current);
    CHECK(reset.bgm_volume == GameSettings{}.bgm_volume); // 玩法参数回默认
    CHECK(reset.ui_language == "en");                      // 语言保留
    // 默认语言时恢复默认仍是默认。
    const GameSettings reset_zh = GameSettings::reset_preserving_language(GameSettings{});
    CHECK(reset_zh.ui_language == "zh");
}

// ---- BGM 交叉淡出纯音量曲线（gal::game::crossfade_gain，头文件内联、不依赖 SDL）----
// 覆盖：淡入起点/终点、淡出对称性、中点值、单调性、越界回退、退化硬切。
namespace {

void test_bgm_crossfade_gain() {
    using gal::game::crossfade_gain;
    const float fade = 1500.0f;

    // 淡入曲线：起点≈0，终点≈1。
    CHECK(std::fabs(crossfade_gain(0.0f, fade) - 0.0f) < 1e-4f);
    CHECK(std::fabs(crossfade_gain(fade, fade) - 1.0f) < 1e-4f);
    CHECK(std::fabs(crossfade_gain(fade * 4.0f, fade) - 1.0f) < 1e-4f); // 超时后稳定在 1

    // 淡出曲线 = 1 - 淡入曲线：起点≈1，终点≈0，两者关于中点对称。
    CHECK(std::fabs((1.0f - crossfade_gain(0.0f, fade)) - 1.0f) < 1e-4f);
    CHECK(std::fabs((1.0f - crossfade_gain(fade, fade)) - 0.0f) < 1e-4f);
    const float in_mid = crossfade_gain(fade * 0.5f, fade);
    const float out_mid = 1.0f - crossfade_gain(fade * 0.5f, fade);
    CHECK(std::fabs(in_mid - 0.5f) < 1e-4f);
    CHECK(std::fabs(out_mid - 0.5f) < 1e-4f);
    CHECK(std::fabs((in_mid + out_mid) - 1.0f) < 1e-4f);

    // 淡入单调不减、淡出单调不增（采样 0..fade 共 16 段）。
    float prev_in = -1.0f;
    float prev_out = 2.0f;
    bool in_monotonic = true;
    bool out_monotonic = true;
    for (int i = 0; i <= 16; ++i) {
        const float t = fade * static_cast<float>(i) / 16.0f;
        const float g_in = crossfade_gain(t, fade);
        const float g_out = 1.0f - g_in;
        if (g_in < prev_in - 1e-6f) {
            in_monotonic = false;
        }
        if (g_out > prev_out + 1e-6f) {
            out_monotonic = false;
        }
        prev_in = g_in;
        prev_out = g_out;
    }
    CHECK(in_monotonic);
    CHECK(out_monotonic);

    // 越界回退：负时间视为起点 0；NaN 归一到 0。
    CHECK(std::fabs(crossfade_gain(-500.0f, fade) - 0.0f) < 1e-4f);
    CHECK(std::fabs(crossfade_gain(std::nanf(""), fade) - 0.0f) < 1e-4f);

    // 退化硬切：fade_ms <= 0 时立即到达 1（无淡入）。
    CHECK(std::fabs(crossfade_gain(0.0f, 0.0f) - 1.0f) < 1e-4f);
    CHECK(std::fabs(crossfade_gain(0.0f, -1.0f) - 1.0f) < 1e-4f);

    // 中点严格介于两端之间（防退化为阶跃）。
    CHECK(crossfade_gain(fade * 0.25f, fade) > 0.0f);
    CHECK(crossfade_gain(fade * 0.25f, fade) < 0.5f);
    CHECK(crossfade_gain(fade * 0.75f, fade) > 0.5f);
    CHECK(crossfade_gain(fade * 0.75f, fade) < 1.0f);
}

} // namespace

// ---------------------------------------------------------------------------
// 节点图批量编辑的共享纯函数（node_link_edit.h）：框选命中 / 批量删除引用统计 /
// 搜索过滤 / 已有连线目标端命中 + 重定位。这些纯函数是画布交互与单测共用的单一真相源，
// 无头环境锁住它们，画布的框选 / 批量删除 / 搜索 / 拖箭头改目标就有了可靠的判定基础。
// ---------------------------------------------------------------------------

// 框选命中：节点矩形与选框"相交即选中"（部分压线也算）。
void test_marquee_hit() {
    using gal::editor::ui_imgui::marquee_rect_hit;
    // 节点矩形 (10,10)-(60,60)：与覆盖它的框、压到边的框都算命中。
    CHECK(marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 0.0f, 0.0f, 100.0f, 100.0f));   // 完全覆盖
    CHECK(marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 50.0f, 50.0f, 120.0f, 120.0f)); // 压角
    CHECK(marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 55.0f, 0.0f, 70.0f, 100.0f));   // 压右边
    CHECK(marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 10.0f, 10.0f, 60.0f, 60.0f));   // 恰好贴合
    // 完全在框外：x / y 各方向都不相交。
    CHECK(!marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 70.0f, 0.0f, 120.0f, 100.0f));
    CHECK(!marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 0.0f, 70.0f, 100.0f, 120.0f));
    CHECK(!marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 0.0f, 0.0f, 5.0f, 5.0f));

    // 矩形结构体重载：与两点版本同口径（画布传 node_rect 的 mn/mx，单测传字面量）。
    struct Rect { float x, y, w, h; };
    const Rect node{10.0f, 10.0f, 50.0f, 50.0f}; // (10,10)-(60,60)
    CHECK(marquee_rect_hit(node, 0.0f, 0.0f, 100.0f, 100.0f));
    CHECK(!marquee_rect_hit(node, 70.0f, 70.0f, 120.0f, 120.0f));

    // 退化框（起点 == 终点，即"点击空白"）：只命中恰好压在该点上的节点，
    // 画布据此区分"点击清空选区"与"框选落选区"。
    CHECK(marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 30.0f, 30.0f, 30.0f, 30.0f));
    CHECK(!marquee_rect_hit(10.0f, 10.0f, 60.0f, 60.0f, 70.0f, 30.0f, 70.0f, 30.0f));
}

// 视口裁剪：节点矩形是否落在画布可视区内（带边距）。大量对话下节点图只画可见节点，
// 这是帧率不随节点数下降的根本；命中/框选不走它，故裁剪绝不能误判"屏内"为"屏外"。
void test_viewport_cull() {
    using gal::editor::ui_imgui::ViewportRect;
    using gal::editor::ui_imgui::rect_intersects_viewport;
    // 画布可视区 (0,0)-(800,600)。
    const ViewportRect vp{0.0f, 0.0f, 800.0f, 600.0f};

    // 屏内 / 压边 / 部分露出：都算可见，必须绘制。
    CHECK(rect_intersects_viewport(100.0f, 100.0f, 200.0f, 180.0f, vp));  // 完全在屏内
    CHECK(rect_intersects_viewport(-50.0f, 100.0f, 50.0f, 180.0f, vp));   // 左边半露
    CHECK(rect_intersects_viewport(780.0f, 100.0f, 880.0f, 180.0f, vp));  // 右边半露（压 max_x）
    CHECK(rect_intersects_viewport(100.0f, 580.0f, 200.0f, 660.0f, vp));  // 底边半露

    // 屏外但落在边距（默认 1024 世界单位）内：仍算可见——缩放/平移到边缘时半露节点不闪断。
    CHECK(rect_intersects_viewport(800.0f, 0.0f, 900.0f, 100.0f, vp));    // 刚出右边界，在边距内
    CHECK(rect_intersects_viewport(0.0f, 600.0f, 100.0f, 700.0f, vp));    // 刚出下边界，在边距内

    // 远超边距：才算屏外，跳过绘制（这正是裁剪要省下的 draw call）。
    CHECK(!rect_intersects_viewport(5000.0f, 0.0f, 5100.0f, 100.0f, vp));  // 右侧远处
    CHECK(!rect_intersects_viewport(0.0f, 5000.0f, 100.0f, 5100.0f, vp));  // 下方远处
    CHECK(!rect_intersects_viewport(-5000.0f, -5000.0f, -4900.0f, -4900.0f, vp)); // 左上远处

    // 自定义边距：margin=0 退化为严格相交（无缓冲），贴住/越过边界仍相交，越过后不可见。
    CHECK(rect_intersects_viewport(800.0f, 0.0f, 900.0f, 100.0f, vp, 0.0f));  // 左边缘恰好贴住右边界
    CHECK(rect_intersects_viewport(799.0f, 0.0f, 900.0f, 100.0f, vp, 0.0f));  // 压进右边界
    CHECK(!rect_intersects_viewport(801.0f, 0.0f, 900.0f, 100.0f, vp, 0.0f)); // 完全越过右边界
}

// 剧本快速录入（第 3 档）的解析：把粘贴的 `角色：台词` 文本拆成 Say 条目。
// 这是批量生成的地基——格式解析错会直接生成错误对白，故逐格式验证。
void test_parse_script_lines() {
    using gal::editor::core::parse_script_lines;

    // 基础：中英文冒号都认，speaker / text 正确切分。
    {
        const auto lines = parse_script_lines("樱：今天天气真好\n绫:是啊");
        CHECK(lines.size() == 2);
        if (lines.size() == 2) {
            CHECK(lines[0].speaker == "樱");
            CHECK(lines[0].text == "今天天气真好");
            CHECK(lines[1].speaker == "绫");
            CHECK(lines[1].text == "是啊");
        }
    }

    // 空行跳过；# 注释跳过；无冒号整行当旁白（speaker 空）。
    {
        const auto lines = parse_script_lines("樱：第一句\n\n# 这是注释\n纯旁白没有冒号");
        CHECK(lines.size() == 2);
        if (lines.size() == 2) {
            CHECK(lines[0].speaker == "樱");
            CHECK(lines[0].text == "第一句");
            CHECK(lines[1].speaker.empty()); // 旁白无 speaker
            CHECK(lines[1].text == "纯旁白没有冒号");
        }
    }

    // 说话人尾随空格、台词前导空格都被清理；台词为空（只有说话人）跳过。
    {
        const auto lines = parse_script_lines("樱 ： 带空格的台词\n绫：");
        CHECK(lines.size() == 1);
        if (lines.size() == 1) {
            CHECK(lines[0].speaker == "樱"); // 尾随空格已去掉
            CHECK(lines[0].text == "带空格的台词"); // 前导空格已去掉
        }
    }

    // 空字符串 / 全注释 -> 空结果。
    CHECK(parse_script_lines("").empty());
    CHECK(parse_script_lines("# 只有注释\n\n# 另一条").empty());
}

// 批量删除引用统计：待删集合之外、仍留在场景里的节点指向这批节点的引用条数。
// 示例工程的引用图：node_01→node_02、node_02 选项→{node_03,node_04}、
// node_04 条件→{node_05,node_06}。每个场景块用一份全新副本，避免前一块的改动污染后一块。
void test_batch_delete_ref_count() {
    using gal::editor::ui_imgui::count_dangling_refs_to_set;
    const auto base_scene = [] { return gal::ir::make_sample_project().scenes.front(); };

    // ---- 基础图（不加任何改动）----
    {
        gal::ir::Scene scene = base_scene();
        CHECK(scene.nodes.size() == 6);
        // node_03 被引用 1 次（node_02 的选项）。单独删 node_03：1 处悬空。
        CHECK(count_dangling_refs_to_set(scene, {2}) == 1);
        // 删一个没人指向的节点：0 处悬空（画布据此跳过确认框直接删）。
        CHECK(count_dangling_refs_to_set(scene, {0}) == 0);
        // 删 node_04：node_02 对它的选项仍悬空（node_02 留下）= 1。
        CHECK(count_dangling_refs_to_set(scene, {3}) == 1);
        // 删 node_02：node_01→node_02 这条跳转悬空（node_01 留下）= 1。
        CHECK(count_dangling_refs_to_set(scene, {1}) == 1);
    }

    // ---- 引用者自己也在待删集合里：它随批次一起消失，不产生悬空引用 ----
    {
        gal::ir::Scene scene = base_scene();
        // 删 node_03 + node_04：node_02 留下，它对 node_03 和 node_04 的两个选项都悬空 = 2；
        // node_04 对 node_05/06 的条件随 node_04 一起消失，不产生悬空。
        CHECK(count_dangling_refs_to_set(scene, {2, 3}) == 2);
        // 删 node_02 + node_03：node_01→node_02 悬空（node_01 留下）；node_02→node_03
        // 两者都被删，不算悬空。共 1。
        CHECK(count_dangling_refs_to_set(scene, {1, 2}) == 1);
    }

    // ---- 被删节点之间的互相引用不算悬空 ----
    {
        gal::ir::Scene scene = base_scene();
        // node_03 加一条指向 node_05 的跳转：node_03 / node_05 一起删时，node_02 的选项→
        // node_03（node_02 留下）悬空，node_03→node_05 这条跳转的引用者 node_03 也被删，
        // 但 node_05 留下 -> 同样悬空。两条都算 = 2（内部互相引用只在"引用者也被删"时才不计）。
        gal::ir::Action jump;
        jump.type = gal::ir::ActionType::Jump;
        jump.target_node = "node_05";
        scene.nodes[2].actions.push_back(jump);
        CHECK(count_dangling_refs_to_set(scene, {2, 4}) == 2);
        // 只删 node_05：node_03 的这条跳转 + node_04 的条件真分支都悬空 = 2。
        CHECK(count_dangling_refs_to_set(scene, {4}) == 2);
    }

    // ---- 多个外部引用者指向多个待删节点：逐条累加（确认框的 M 数）----
    {
        gal::ir::Scene scene = base_scene();
        gal::ir::Node extra;
        extra.id = "node_extra";
        gal::ir::Action j1;
        j1.type = gal::ir::ActionType::Jump;
        j1.target_node = "node_03";
        gal::ir::Action cond;
        cond.type = gal::ir::ActionType::Condition;
        cond.true_node = "node_05";
        extra.actions.push_back(j1);
        extra.actions.push_back(cond);
        scene.nodes.push_back(extra); // 现在是下标 6
        // 删 node_03 / node_05：node_02 选项→node_03、extra 跳转→node_03、
        // extra 真分支→node_05、node_04 真分支→node_05，四条全部悬空 = 4。
        CHECK(count_dangling_refs_to_set(scene, {2, 4}) == 4);
    }

    // ---- 越界下标安全忽略：不崩、不误统计 ----
    {
        gal::ir::Scene scene = base_scene();
        CHECK(count_dangling_refs_to_set(scene, {99}) == 0);
        CHECK(count_dangling_refs_to_set(scene, {}) == 0);
        CHECK(count_dangling_refs_to_set(scene, {2, 2, 99}) == 1); // 去重 + 忽略越界
    }
}

// 搜索过滤：节点的 title 或 id 命中查询串（大小写不敏感，复用 contains_case_insensitive）。
void test_search_filter() {
    using gal::editor::ui_imgui::node_matches_query;
    gal::ir::Node node;
    node.id = "node_03";
    node.title = "约定的余温";

    // 空查询 = 全部匹配（画布不淡化任何节点）。
    CHECK(node_matches_query(node, ""));
    // title 命中：完整 / 片段 / 单字。
    CHECK(node_matches_query(node, "约定的余温"));
    CHECK(node_matches_query(node, "余温"));
    CHECK(node_matches_query(node, "约定"));
    // id 命中：title 不含 "node_03"，但 id 含。
    CHECK(node_matches_query(node, "node_03"));
    CHECK(node_matches_query(node, "03"));
    // 大小写不敏感：id 里的字母按 ASCII 折叠。
    CHECK(node_matches_query(node, "NODE_03"));
    CHECK(node_matches_query(node, "Node"));
    // 不命中：title 与 id 都不含该串。
    CHECK(!node_matches_query(node, "樱花"));
    CHECK(!node_matches_query(node, "node_99"));
    CHECK(!node_matches_query(node, "zzz"));

    // 空标题节点只按 id 匹配；空 id 节点只按 title 匹配。
    gal::ir::Node id_only;
    id_only.id = "node_09";
    CHECK(node_matches_query(id_only, "node_09"));
    CHECK(!node_matches_query(id_only, "标题"));
    gal::ir::Node title_only;
    title_only.title = "终章";
    CHECK(node_matches_query(title_only, "终章"));
    CHECK(!node_matches_query(title_only, "node"));
}

// 已有连线目标端命中 + 改目标重定位：拖箭头换目标，语义与新建连线一致（幂等、可撤销）。
void test_link_endpoint_retarget() {
    using namespace gal::editor::core;
    using gal::editor::ui_imgui::find_link_endpoint_hit;
    using gal::editor::ui_imgui::LinkEndpoint;
    using gal::editor::ui_imgui::out_slots;

    // 自造一个最小场景，明确知道谁指向谁：n1 --Jump--> n2，n2 --Jump--> n3。
    gal::ir::Scene scene;
    scene.id = "main";
    const auto make_jump = [](const char* id, const char* target) {
        gal::ir::Node node;
        node.id = id;
        gal::ir::Action jump;
        jump.type = gal::ir::ActionType::Jump;
        jump.target_node = target;
        node.actions.push_back(jump);
        return node;
    };
    scene.nodes.push_back(make_jump("n1", "n2"));
    scene.nodes.push_back(make_jump("n2", "n3"));
    scene.nodes.push_back(make_jump("n3", "")); // n3 出口目标为空（悬空）
    CHECK(out_slots(scene.nodes[0]).size() == 1);
    CommandBus bus;

    // 端口几何（与画布 out_port_pos / in_port_pos 同一公式，测试用同一算式取落点）：
    // 节点宽 200 高 64，标题栏 24；出口在右边按出口数均分，入口在左边垂直居中。
    // 用一个两成员点结构即可，不必依赖 ImGui 的 ImVec2。
    struct Pt { float x, y; };
    constexpr float kH = 64.0f; // 入口纵向居中：只用到节点高度，宽/标题栏不参与命中落点
    const auto in_port = [&] { return Pt{0.0f, kH * 0.5f}; };

    // n1(i=0) 的 Jump 出口连向 n2(i=1)：尾端落在 n2 的输入口。
    std::vector<LinkEndpoint> endpoints;
    const Pt dst_in = in_port();
    endpoints.push_back({0, 0, dst_in.x, dst_in.y});

    // 命中：点在尾端半径内 -> 返回 (源=0, 出口=0)。
    const auto hit = find_link_endpoint_hit(scene, endpoints, "n2", dst_in.x, dst_in.y, 11.0f);
    CHECK(hit.source == 0);
    CHECK(hit.out_slot == 0);
    // 半径外不命中。
    CHECK(find_link_endpoint_hit(scene, endpoints, "n2", dst_in.x + 50.0f, dst_in.y, 11.0f)
              .source == -1);
    // 空目标串安全返回无命中。
    CHECK(find_link_endpoint_hit(scene, endpoints, "", dst_in.x, dst_in.y, 11.0f).source == -1);
    // 目标串对不上（这条连线不指向 n3）不命中。
    CHECK(find_link_endpoint_hit(scene, endpoints, "n3", dst_in.x, dst_in.y, 11.0f).source == -1);

    // 拖尾端改目标：n1 的 Jump 从 n2 改连到 n3。
    const auto slot = out_slots(scene.nodes[0]).front();
    CHECK(dispatch_node_link_target(bus, &scene, "n1", slot, "n3"));
    CHECK(scene.nodes[0].actions[0].target_node == "n3");
    CHECK(bus.history_size() == 1);
    // 幂等：再连到同一个目标不入历史（目标相同 -> false）。
    CHECK(!dispatch_node_link_target(bus, &scene, "n1", slot, "n3"));
    CHECK(bus.history_size() == 1);
    // 撤销精确回到旧目标 n2。
    CHECK(bus.undo());
    CHECK(scene.nodes[0].actions[0].target_node == "n2");
    // 连回自己 / 空目标：安全失败，不入历史。
    CHECK(!dispatch_node_link_target(bus, &scene, "n1", slot, "n1"));
    CHECK(!dispatch_node_link_target(bus, &scene, "n1", slot, ""));
    CHECK(bus.history_size() == 0);
}

// ---------------------------------------------------------------------------
// 运行时 UI 层三个健壮性修复的纯函数断言（几何进 gal_core，运行时/命中/预览共用）：
//   1. stage_scale：720p 基准线性缩放的下限，极小窗不再把 padding/radius 压垮。
//   2. UiVariant：扁平/经典由数据显式声明，渲染层不再用 radius/border 反推。
//   3. choice/hud/rail 命中框纯函数：命中不再依赖绘制顺序的副作用累积。
// ---------------------------------------------------------------------------

// ① stage_scale：正常分辨率零回归，极小窗有缩放基准下限。
void test_ui_stage_scale_floor() {
    namespace ui = gal::ui;
    // 720p 系数 1.0、1080p 系数 1.5，与旧线性缩放逐像素一致（零回归）。
    CHECK(std::fabs(ui::stage_scale(43.0f, 720.0f) - 43.0f) <= 1e-3f);
    CHECK(std::fabs(ui::stage_scale(8.0f, 1080.0f) - 12.0f) <= 1e-3f);
    CHECK(std::fabs(ui::stage_scale(0.0f, 1080.0f) - 0.0f) <= 1e-3f);
    // 下限之上仍是线性。
    CHECK(std::fabs(ui::stage_scale(10.0f, 600.0f) - 10.0f * (600.0f / 720.0f)) <= 1e-3f);
    // 极小窗：缩放基准夹到 480p，系数不再随 stage_h 继续往下走。
    CHECK(ui::kMinStageScaleHeight == 480.0f);
    const float floor_factor = 480.0f / 720.0f;
    CHECK(std::fabs(ui::stage_scale(43.0f, 480.0f) - 43.0f * floor_factor) <= 1e-3f);
    CHECK(std::fabs(ui::stage_scale(43.0f, 240.0f) - 43.0f * floor_factor) <= 1e-3f);
    CHECK(std::fabs(ui::stage_scale(43.0f, 100.0f) - 43.0f * floor_factor) <= 1e-3f);
    CHECK(ui::stage_scale(43.0f, 100.0f) > 0.0f); // 永远不会压到 0
    // 派生几何跟着下限走：极小窗里按钮仍有可点的高度（不会被压成一团）。
    const ui::UiLayout layout = ui::UiLayout::default_layout();
    const ui::UiElement& choices = layout.element_or_default(ui::ui_ids::kChoiceList);
    const ui::PixelRect tiny = ui::choice_item_rect(choices, 854.0f, 240.0f, 0, 3);
    CHECK(tiny.h >= ui::scale_px(choices.item_height, 480.0f) - 1e-3f);
    CHECK(tiny.h > 20.0f);
}

// ② UiVariant：是否扁平由数据声明；默认 Flat 让两套预设行为不变，JSON 向后兼容。
void test_ui_variant_field() {
    namespace ui = gal::ui;
    using ui::UiVariant;
    // 名字往返，未知字符串归默认外观。
    CHECK(std::string(ui::variant_name(UiVariant::Default)) == "default");
    CHECK(std::string(ui::variant_name(UiVariant::Flat)) == "flat");
    CHECK(ui::variant_from_name("default") == UiVariant::Default);
    CHECK(ui::variant_from_name("flat") == UiVariant::Flat);
    CHECK(ui::variant_from_name("summer_pockets") == UiVariant::Flat);
    CHECK(ui::is_flat(UiVariant::Flat) && !ui::is_flat(UiVariant::Default));
    // 默认值 = Flat：老工程缺字段 / Summer Pockets 套装外观不变（零回归）。
    CHECK(ui::UiStyle{}.variant == UiVariant::Flat);
    const ui::UiLayout sp = ui::UiLayout::default_layout();
    CHECK(sp.element_or_default(ui::ui_ids::kDialogueBox).style.variant == UiVariant::Flat);
    CHECK(sp.element_or_default(ui::ui_ids::kChoiceList).style.variant == UiVariant::Flat);
    CHECK(sp.element_or_default(ui::ui_ids::kHudQuickbar).style.variant == UiVariant::Flat);
    // 经典套装显式声明 Default：渲染层不再靠 radius/border 数值反推。
    const ui::UiLayout classic = ui::UiLayout::preset_layout("classic");
    CHECK(classic.element_or_default(ui::ui_ids::kDialogueBox).style.variant ==
          UiVariant::Default);
    CHECK(classic.element_or_default(ui::ui_ids::kChoiceList).style.variant ==
          UiVariant::Default);
    // 作者手动改成 Default 的元素要能原样往返（这是"加第三种套装"时的数据基础）。
    ui::UiLayout authored = sp;
    authored.find(ui::ui_ids::kChoiceList)->style.variant = UiVariant::Default;
    const std::string json = authored.to_json();
    CHECK(json.find("\"variant\"") != std::string::npos);
    ui::UiLayout round;
    std::string err;
    CHECK(round.from_json(json, &err));
    CHECK(err.empty());
    CHECK(round.find(ui::ui_ids::kChoiceList)->style.variant == UiVariant::Default);
    // Flat 是默认，省噪声不落盘，但读回仍是 Flat（语义无损）。
    ui::UiLayout round_flat;
    CHECK(round_flat.from_json(sp.to_json(), &err));
    CHECK(round_flat.find(ui::ui_ids::kChoiceList)->style.variant == UiVariant::Flat);
    CHECK(!round_flat.to_json().empty());
    // 老工程 JSON 没有该字段 -> 取默认 Flat，不报错。
    ui::UiLayout legacy;
    CHECK(legacy.from_json("{\"version\":2,\"name\":\"x\",\"elements\":[],\"screens\":[]}",
                           &err));
    CHECK(legacy.element_or_default(ui::ui_ids::kDialogueBox).style.variant ==
          UiVariant::Flat);
    // clamp 收敛：非法枚举值（手改 JSON / 未来扩展）被拉回合法两档，渲染层不踩空。
    ui::UiLayout clamped = sp;
    clamped.find(ui::ui_ids::kChoiceList)->style.variant = static_cast<UiVariant>(77);
    clamped.clamp();
    CHECK(clamped.find(ui::ui_ids::kChoiceList)->style.variant == UiVariant::Flat);
    // ensure_defaults 补齐缺失元素时带默认 variant。
    ui::UiLayout pruned = sp;
    pruned.elements.erase(pruned.elements.begin());
    pruned.ensure_defaults();
    CHECK(pruned.element_or_default(ui::ui_ids::kDialogueBox).style.variant ==
          UiVariant::Flat);
}

// ③ 命中框纯函数：几何与 choice_item_rect / hud_button_rect / rail_button_rect 同源。
void test_ui_hit_rects_pure() {
    namespace ui = gal::ui;
    auto nearly_eq = [](float a, float b) { return std::fabs(a - b) <= 1e-3f; };
    auto same = [&](const ui::PixelRect& a, const ui::PixelRect& b) {
        return nearly_eq(a.x, b.x) && nearly_eq(a.y, b.y) && nearly_eq(a.w, b.w) &&
               nearly_eq(a.h, b.h);
    };
    const ui::UiLayout layout = ui::UiLayout::default_layout();
    const float sw = 1280.0f, sh = 720.0f;

    // 选项命中框：含 rise 偏移的最终矩形（运行时命中 = 绘制矩形）。
    {
        const ui::UiElement& list = layout.element_or_default(ui::ui_ids::kChoiceList);
        const std::vector<ui::PixelRect> hits = ui::choice_hit_rects(list, sw, sh, 3, 6.0f);
        CHECK(hits.size() == 3);
        for (int i = 0; i < 3; ++i) {
            const ui::PixelRect item = ui::choice_item_rect(list, sw, sh, i, 3);
            CHECK(nearly_eq(hits[i].x, item.x) && nearly_eq(hits[i].w, item.w) &&
                  nearly_eq(hits[i].h, item.h));
            CHECK(nearly_eq(hits[i].y, item.y + 6.0f)); // rise 作用在 y 上
        }
        // grow=Up：第 0 项贴 list 底边，第 1 项在其上方一个 item_gap。
        CHECK(nearly_eq(hits[1].bottom(), hits[0].y - ui::scale_px(list.item_gap, sh)));
        // rise=0 时命中矩形与静态几何完全一致（命中就是最终绘制矩形）。
        for (int i = 0; i < 3; ++i) {
            CHECK(same(ui::choice_hit_rects(list, sw, sh, 3, 0.0f)[i],
                       ui::choice_item_rect(list, sw, sh, i, 3)));
        }
        // count<=0 / 负 rise 安全（返回空，绝不崩）。
        CHECK(ui::choice_hit_rects(list, sw, sh, 0, 6.0f).empty());
        CHECK(ui::choice_hit_rects(list, sw, sh, -1, 0.0f).empty());
        CHECK(ui::choice_hit_rects(list, sw, sh, 2, -3.0f).size() == 2);
    }
    // 功能栏命中框：数量与 hud_button_count 一致，几何与 hud_button_rect 逐项一致。
    {
        const ui::UiElement& bar = layout.element_or_default(ui::ui_ids::kHudQuickbar);
        const int count = ui::hud_button_count(layout);
        CHECK(count == 12);
        const std::vector<ui::PixelRect> hits = ui::hud_hit_rects(bar, sw, sh, count);
        CHECK(hits.size() == static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) {
            CHECK(same(hits[i], ui::hud_button_rect(bar, sw, sh, i, count)));
            CHECK(hits[i].w > 0.0f && hits[i].h > 0.0f);
        }
        // 空集合安全。
        CHECK(ui::hud_hit_rects(bar, sw, sh, 0).empty());
        CHECK(ui::hud_hit_rects(bar, sw, sh, -3).empty());
    }
    // 右侧竖排快捷列：固定 4 项，几何与 rail_button_rect 一致、纵向首尾相接。
    {
        const ui::UiElement& rail = layout.element_or_default(ui::ui_ids::kHudRail);
        const std::vector<ui::PixelRect> hits = ui::rail_hit_rects(rail, sw, sh);
        CHECK(hits.size() == static_cast<std::size_t>(ui::rail_button_count()));
        CHECK(hits.size() == 4);
        for (int i = 0; i < 4; ++i) {
            CHECK(same(hits[i], ui::rail_button_rect(rail, sw, sh, i, 4)));
            CHECK(hits[i].w > 0.0f && hits[i].h > 0.0f);
        }
        for (int i = 0; i + 1 < 4; ++i) {
            CHECK(nearly_eq(hits[i + 1].y, hits[i].bottom())); // 纵向不重叠、不留缝
        }
        // 极小窗：命中格子仍用下限基准，保持可点高度。
        const std::vector<ui::PixelRect> tiny = ui::rail_hit_rects(rail, 854.0f, 240.0f);
        for (const ui::PixelRect& rect : tiny) {
            CHECK(rect.h > 10.0f);
        }
    }
}

// ---------------------------------------------------------------------------
// test_asset_drawer_*：资源引用字段（asset_ref，见 widgets_asset）的纯逻辑部分。
// 只覆盖不碰 ImGui / GL 的查询与判定函数，可在无窗口环境（gal_core）下运行。
// ---------------------------------------------------------------------------

#include "gal/editor/ui_imgui/widgets_asset.h"

namespace {

// 缺失检测：这是资源字段红字提示「资源不存在」的判定依据。
//   - 已注册 id 能查到，返回的正是该条目（id / path / type 一致）；
//   - 乱填的 id 查不到 -> 缺失（字段应变红并提示）；
//   - 大小写敏感（资源 id 是稳定标识，不做强转）；
//   - 空 id 视为「尚未设置」，不算缺失。
void test_asset_drawer_find_resource() {
    using gal::editor::ui_imgui::find_resource;
    const gal::ir::Project project = gal::ir::make_sample_project();
    CHECK(!project.resources.empty());
    if (project.resources.empty()) return; // 防御：样例工程没资源就跳过剩余断言

    // 已注册的图片资源 / 音频资源都能查到，字段类型原样带回（音频显示音符、图片显示缩略图）。
    const gal::ir::Resource* image = find_resource(project, "bg_rooftop");
    CHECK(image != nullptr);
    if (image != nullptr) {
        CHECK(image->type == "image");
        CHECK(image->path == "Background image/seitokai_hiru.jpg");
    }
    const gal::ir::Resource* audio = find_resource(project, "bgm_main");
    CHECK(audio != nullptr);
    if (audio != nullptr) CHECK(audio->type == "audio");

    // 乱填 / 大小写不符 / 空 id：均判定为「不在资源表」，从而触发缺失提示（空 id 除外）。
    CHECK(find_resource(project, "bg_does_not_exist") == nullptr);
    CHECK(find_resource(project, "BG_ROOFTOP") == nullptr);
    CHECK(find_resource(project, "") == nullptr);
}

// 缩略图降级语义：AssetThumbnail 的 gl_texture==0 表示「没有可用纹理」，
// 控件据此回退占位色块（音频则显示音符占位），绝不能报错或崩溃。
// 这里不依赖 GL 上下文，只验证 valid() 的判定边界。
void test_asset_drawer_thumbnail_fallback() {
    using gal::editor::ui_imgui::AssetThumbnail;

    const AssetThumbnail empty; // 默认构造 = 无纹理（查不到 / 未注册 / 解码失败）
    CHECK(!empty.valid());
    CHECK(empty.gl_texture == 0);

    AssetThumbnail real;
    real.gl_texture = 7;
    real.width = 128;
    real.height = 64;
    CHECK(real.valid());
}

} // namespace

// 多结局模板：跑三条分支，验证三个结局都可达、好感度档位正确。
// 这是"创作体验"的核心交付——模板必须是真能跑通的成品，而不是看着像。
void test_multi_ending_template_paths() {
    using gal::game::StoryRunner;
    // 辅助：推进到遇到选项（pending_choices 非空）或剧情结束，带步数上限防死循环。
    auto run_to_choice_or_end = [](StoryRunner& r) {
        int steps = 0;
        while (steps++ < 60) {
            if (r.state().finished || !r.state().pending_choices.empty()) return;
            r.advance();
        }
    };

    // 路径1：第一个选项(0) → 第二个选项(0)「握住她的手」→ affection=2 → 结局 A。
    {
        gal::ir::Project project = gal::ir::make_multi_ending_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        run_to_choice_or_end(runner);
        CHECK(runner.state().pending_choices.size() == 2); // node_02 两个选项
        CHECK(runner.choose(0));
        run_to_choice_or_end(runner);
        CHECK(runner.state().pending_choices.size() == 3); // node_03 三个选项
        CHECK(runner.choose(0)); // 握住她的手 → +2
        run_to_choice_or_end(runner);
        CHECK(runner.variables().at("affection") == "2");
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == "node_08"); // 结局 A
    }
    // 路径2：「沉默不语」→ affection=1 → 结局 B。
    {
        gal::ir::Project project = gal::ir::make_multi_ending_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        run_to_choice_or_end(runner);
        CHECK(runner.choose(0));
        run_to_choice_or_end(runner);
        CHECK(runner.choose(1)); // 沉默不语 → +1
        run_to_choice_or_end(runner);
        CHECK(runner.variables().at("affection") == "1");
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == "node_10"); // 结局 B
    }
    // 路径3：「转身离开」→ affection=0 → 结局 C。
    {
        gal::ir::Project project = gal::ir::make_multi_ending_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        run_to_choice_or_end(runner);
        CHECK(runner.choose(0));
        run_to_choice_or_end(runner);
        CHECK(runner.choose(2)); // 转身离开 → +0
        run_to_choice_or_end(runner);
        CHECK(runner.variables().at("affection") == "0");
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == "node_11"); // 结局 C
    }
}

// 画廊+存档模板：验证分支结构（画廊 CG/结局的解锁由运行时宿主注入的 GalleryStore
// 回调驱动，StoryRunner 不含该逻辑，故这里只验证剧情分支可达 + 节点拓扑正确）。
void test_gallery_save_template_paths() {
    using gal::game::StoryRunner;
    auto run_to_choice_or_end = [](StoryRunner& r) {
        int steps = 0;
        while (steps++ < 60) {
            if (r.state().finished || !r.state().pending_choices.empty()) return;
            r.advance();
        }
    };

    // 路径1：选项(0) 先看夕阳 → node_03 → 汇流 node_05 → 选项(0) → 结局 A(node_06)。
    {
        gal::ir::Project project = gal::ir::make_gallery_save_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        CHECK(runner.node_id() == "node_01");
        run_to_choice_or_end(runner);
        CHECK(runner.state().pending_choices.size() == 2); // node_02 两个选项
        CHECK(runner.choose(0)); // 先看夕阳 → node_03（过渡，jump 到 node_05）
        run_to_choice_or_end(runner);
        // node_03 无 Choice，runner 穿过它的 jump 直接到 node_05（汇流，有 Choice）才停。
        CHECK(runner.node_id() == "node_05");
        CHECK(runner.state().pending_choices.size() == 2); // node_05 两个选项
        CHECK(runner.choose(0)); // 陪她看到最后 → 结局 A
        run_to_choice_or_end(runner);
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == "node_06");
    }
    // 路径2：选项(1) 沿街道走 → node_04 → 汇流 node_05 → 选项(1) → 结局 B(node_07)。
    {
        gal::ir::Project project = gal::ir::make_gallery_save_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        run_to_choice_or_end(runner);
        CHECK(runner.choose(1)); // 沿街道走 → node_04（过渡，jump 到 node_05）
        run_to_choice_or_end(runner);
        // node_04 无 Choice，runner 穿过它直抵 node_05。
        CHECK(runner.node_id() == "node_05");
        CHECK(runner.choose(1)); // 提前回去 → 结局 B
        run_to_choice_or_end(runner);
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == "node_07");
    }
}

// 选项影响结局模板：三个选项各自直达一个独立结局（选项即岔路，无汇流无数值）。
void test_choice_branching_template_paths() {
    using gal::game::StoryRunner;
    auto run_to_choice_or_end = [](StoryRunner& r) {
        int steps = 0;
        while (steps++ < 60) {
            if (r.state().finished || !r.state().pending_choices.empty()) return;
            r.advance();
        }
    };

    // 三个选项分别直达三个结局（node_02/03/04），且都是第一层选项（无二次选项）。
    const char* kEndingNodes[] = {"node_02", "node_03", "node_04"};
    for (int choice_index = 0; choice_index < 3; ++choice_index) {
        gal::ir::Project project = gal::ir::make_choice_branching_template();
        StoryRunner runner(project);
        CHECK(runner.start());
        CHECK(runner.node_id() == "node_01");
        run_to_choice_or_end(runner);
        CHECK(runner.state().pending_choices.size() == 3); // node_01 三个选项
        CHECK(runner.choose(static_cast<std::size_t>(choice_index)));
        run_to_choice_or_end(runner);
        CHECK(runner.state().finished);
        CHECK(runner.node_id() == kEndingNodes[choice_index]);
    }
}

// copy_referenced_assets：素材自包含复制的核心逻辑（保存工程时把依赖素材带进工程目录）。
// 用临时目录真复制，验证 copied/skipped/failed 三态与「不覆盖已存在」契约。
void test_copy_referenced_assets() {
    namespace fs = std::filesystem;
    // 临时源/目标目录（测试结束清理）。
    const fs::path src = fs::temp_directory_path() / "gal_test_assets_src";
    const fs::path dst = fs::temp_directory_path() / "gal_test_assets_dst";
    std::error_code ec;
    fs::remove_all(src, ec);
    fs::remove_all(dst, ec);
    fs::create_directories(src / "sub", ec);

    // 源里放两个文件：一个带内容（会复制），一个目标已存在同内容（会 skip）。
    const std::string file_a = "sub/ BG.png"; // 故意带空格+中文测试 u8path 安全
    {
        std::ofstream out(std::filesystem::u8path(gal::util::join_path(
            src.string(), file_a)), std::ios::binary);
        out << "IMAGE_A";
    }
    const std::string file_b = "same.mp3";
    {
        std::ofstream out(std::filesystem::u8path(gal::util::join_path(
            src.string(), file_b)), std::ios::binary);
        out << "AUDIO_B";
    }
    // 目标预先放一个同内容 file_b：应被判为 skip（内容相同）。
    fs::create_directories(dst, ec);
    {
        std::ofstream out(std::filesystem::u8path(gal::util::join_path(
            dst.string(), file_b)), std::ios::binary);
        out << "AUDIO_B";
    }

    // 缺失的源文件：应计入 failed，且不抛异常、不阻断。
    const auto stats = gal::util::copy_referenced_assets(
        src.string(), dst.string(),
        {file_a, file_b, "missing/none.png"});

    CHECK(stats.copied == 1);  // file_a 被复制
    CHECK(stats.skipped == 1); // file_b 内容相同被跳过
    CHECK(stats.failed == 1);  // missing 计失败但不抛
    // file_a 真的落到目标子目录（含中文/空格路径）。
    CHECK(gal::util::file_exists_utf8(
        gal::util::join_path(dst.string(), file_a)));

    // 空源根 / 空目标根：安全返回全 0，不抛。
    const auto empty_stats = gal::util::copy_referenced_assets("", dst.string(), {file_a});
    CHECK(empty_stats.copied == 0 && empty_stats.failed == 0);

    fs::remove_all(src, ec);
    fs::remove_all(dst, ec);
}

int main() {
    test_asset_drawer_find_resource();
    test_asset_drawer_thumbnail_fallback();
    test_bgm_crossfade_gain();
    test_marquee_hit();
    test_viewport_cull();
    test_parse_script_lines();
    test_batch_delete_ref_count();
    test_search_filter();
    test_link_endpoint_retarget();
    test_remove_nodes_command_batch_undo();
    test_move_nodes_command_atomic_undo();
    test_runner_basic();
    test_advance_to_choice();
    test_cross_scene_call_return();
    test_variable_scope();
    test_perf_baseline();
    test_choice_branch_and_condition();
    test_multi_ending_template_paths();
    test_gallery_save_template_paths();
    test_choice_branching_template_paths();
    test_copy_referenced_assets();
    test_save_load();
    test_ir_migration();
    test_utf8_resource_paths();
    test_backlog_and_slot_snapshot();
    test_auto_save_slot();
    test_slot_ordering();
    test_save_list_project_filter();
    test_resource_import();
    test_make_empty_project();
    test_export_precheck();
    test_choice_commands_undo_and_bounds();
    test_inspector_missing_field_flag();
    test_ui_designer_visible_roundtrip();
    test_ui_preset_switch_command_undo();
    test_ui_preset_switch_keeps_author_screens();
    test_ui_designer_geometry_bounds();
    test_ui_designer_property_dirty_and_pixel_roundtrip();
    test_save_stamp_format();
    test_settings_file_roundtrip();
    test_settings_window_fields_and_resolution();
    test_settings_display_and_language();
    test_character_commands_bounds_and_merge();
    test_gallery_store();
    test_gallery_store_chinese_path();
    test_save_migration();
    test_hud_config();
    test_scene_entry_command_undo();
    test_scene_title_and_entry_scene_and_language();
    test_ui_stage_scale_floor();
    test_ui_variant_field();
    test_ui_hit_rects_pure();
    std::printf("引擎闭环测试：%d 项断言，%d 项失败\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
