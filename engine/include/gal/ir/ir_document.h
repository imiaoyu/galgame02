#pragma once

// ---------------------------------------------------------------------------
// IR 文档层：编辑器与运行时之间唯一的数据契约。
//
// 数据层级：Project -> Scene -> Node -> Action
//   - Node 是节点图上的一个节点，actions 是它的指令序列
//   - Action 的类型决定执行语义（对白/选项/跳转/变量/背景/立绘/音频/等待/结束）
//   - Project 可完整序列化为 JSON（工程态，可 Git diff），运行时从它构建执行上下文
//
// 设计约束：
//   - 不引用任何 UI 框架 / 图形 / 音频库类型（ImGui、SDL3、Skia 一律不许），纯数据结构。
//     gal::ui::UiLayout 是例外：它是"纯数据 + 纯函数"的界面契约，不依赖任何渲染库，
//     与剧情数据同属工程数据、同生命周期、同一次保存，因此放在 Project 里而不另开文件。
//   - 所有资源用字符串 id 引用，资源路径解析交给 ResourceManager
//   - 表达式（条件分支）用字符串保存，由共享 ExpressionEvaluator 求值
// ---------------------------------------------------------------------------

#include "gal/ui/ui_layout.h"

#include <map>
#include <string>
#include <vector>

namespace gal::ir {

enum class ActionType {
    Say,           // 对白：speaker + text + voice
    Choice,        // 选项：choices[]，每项带 text 与 target_node
    Jump,          // 跳转：target_node
    SetVariable,   // 变量赋值：variable_name + variable_value
    Condition,     // 条件分支：expression 为真走 true_node，否则 false_node
    Background,    // 切换背景：resource_id
    Sprite,        // 立绘：slot + resource_id（resource_id 为空表示隐藏）
    Audio,         // 音频：audio_channel + audio_op + resource_id
    Wait,          // 等待：duration_ms
    End,           // 结束当前节点（无后续）
};

const char* action_type_name(ActionType type);
ActionType action_type_from_name(const std::string& name);

struct Choice {
    std::string text;
    std::string target_node;
};

// 一条指令。字段按语义分组，未使用的字段留空即可（JSON 中不输出）。
//
// TODO(A-01): 目标形态是「Node 持 Component 树」，Action 序列只是其中一种组件
// （DialogueComponent）的存储形式。迁移前不要在此基础上新增横向字段。
struct Action {
    ActionType type = ActionType::Say;

    // Say
    std::string speaker;
    std::string text;
    std::string voice;

    // Choice
    std::vector<Choice> choices;

    // Jump / Condition
    std::string target_node;
    std::string expression;
    std::string true_node;
    std::string false_node;

    // SetVariable
    std::string variable_name;
    std::string variable_value; // 字符串化存储，求值时按字面量类型转换

    // Background / Sprite / Audio
    std::string resource_id;
    std::string slot;           // Sprite 槽位，如 "left" / "right" / "center"
    std::string audio_channel;  // "bgm" / "sfx" / "voice"
    std::string audio_op;       // "play" / "stop" / "pause"

    // Wait
    double duration_ms = 0.0;

    // Sprite 淡入淡出时长（毫秒）。0 表示瞬时切换，>0 时运行时做 crossfade。
    // 也用于表情差分：同一 slot 换图时若 fade_ms>0 则平滑过渡。
    double fade_ms = 0.0;
};

// 节点图上的节点。editor_x / editor_y / parent_id 仅编辑器使用，运行时忽略。
// parent_id 让同一场景的节点组织成层级画布：空串表示顶层，否则是父节点的 id。
// 运行时把整张扁平节点表当作执行图，parent_id 只影响编辑器的显示与导航。
struct Node {
    std::string id;
    std::string title;
    float editor_x = 0.0f;
    float editor_y = 0.0f;
    std::string parent_id;
    std::vector<Action> actions;
};

struct Scene {
    std::string id;
    std::string title;
    std::string entry_node;
    std::vector<Node> nodes;

    const Node* find_node(const std::string& node_id) const;
    Node* find_node(const std::string& node_id);
};

struct Resource {
    std::string id;
    std::string path;
    std::string type; // "image" / "audio"
};

// 角色设定：工程级数据，供「角色」面板集中管理、对白说话人下拉选用。
//
// 与 speaker 的关系（关键语义，勿改）：
//   Say::speaker 存的是**显示名 name**，不是 id。运行时（story_runner /
//   game_ui / save_overlay）直接把 speaker 当姓名渲染，从不查角色表换名字。
//   因此 name 才是"对白里真正被引用"的那一半；id 是稳定标识，供按 id 检索 /
//   将来本地化 / 面板列表 key 使用。改角色显示名不会回填历史对白，属于已知取舍。
struct Character {
    std::string id;          // 稳定标识（对白 speaker 不直接用它，见上方注释）
    std::string name;        // 显示名 = 对白 speaker 的取值
    std::string color;       // 姓名框/对白着色 "#RRGGBB"，空 = 用主题默认
    std::string sprite;      // 立绘资源 id（project.resources 之一），空 = 无
    std::string description; // 设定描述，空 = 无
};

struct Project {
    std::string name = "未命名工程";
    std::string version = "1.0";
    std::string entry_scene;
    std::vector<Scene> scenes;
    std::map<std::string, std::string> initial_variables;
    std::vector<Resource> resources;

    // 角色设定表。老工程没有 characters 字段时读回为空 vector（向后兼容），
    // 对白 speaker 仍是自由文本，缺角色表只影响"下拉候选"与"着色"，不影响加载。
    std::vector<Character> characters;

    // 界面布局属于工程数据：作者调好的对话框/姓名框/选项位置要跟着工程走，
    // 而不是靠引擎源码里的常量。默认值即"内置外观"，老工程没有 ui 字段时静默使用默认。
    gal::ui::UiLayout ui = gal::ui::UiLayout::default_layout();

    const Scene* find_scene(const std::string& scene_id) const;
    Scene* find_scene(const std::string& scene_id);
};

// ---------------------------------------------------------------------------
// 角色相关的纯查询：供对白说话人下拉、角色面板删除提示、运行时着色共用。
// 全部只读、无副作用、不依赖任何 UI 库，便于单测。
// ---------------------------------------------------------------------------

// 按显示名找角色（speaker 存的是 name，所以按 name 检索）。找不到返回 nullptr。
const Character* find_character_by_name(const Project& project, const std::string& speaker_name);

// 说话人下拉的候选项：所有非空 name，去重保序。返回的是 name 列表（speaker 的合法取值）。
// 角色表为空时返回空 vector，调用方据此回退到手动输入。
std::vector<std::string> speaker_options(const Project& project);

// 工程内引用某显示名的对白条数（角色面板删除前提示"有 N 处对白引用此角色"）。
int count_speaker_references(const Project& project, const std::string& speaker_name);

// 序列化 / 反序列化。失败时 error 给出原因。
std::string project_to_json(const Project& project);
bool project_from_json(const std::string& json, Project* out, std::string* error);
bool project_save(const Project& project, const std::string& path, std::string* error);
bool project_load(const std::string& path, Project* out, std::string* error);

// 标准示例工程「樱花下的约定」：4 场景节点、选项分支、变量条件、资源占位。
// 供 Demo 与自动化测试共用，保证"示例"与"引擎能力"不会漂移。
Project make_sample_project();

// 空白工程：结构与示例工程一致（entry_scene + 一个初始场景 + 一个初始节点），
// 但 characters / resources / initial_variables 全空、ui 用内置默认布局。
// 供「新建工程」向导使用：作者从零起步，而不是去改示例工程再一点点删。
// create_opening_say=true 时给初始节点一句占位对白，打开编辑器就有内容可改。
Project make_empty_project(const std::string& name,
                           const std::string& scene_title,
                           bool create_opening_say = false);

// 多结局模板：一个可直接改的「好感度 → 3 结局」分支骨架，供新建工程向导选用。
// 演示 GAL 分支的灵魂——用 SetVariable 累积好感度、两级 Condition 按阈值把
// 三个结局串起来、各结局 End 收尾。作者从"改一个已经能跑通的成品"起步。
Project make_multi_ending_template();

// 画廊 + 存档模板：演示两个"系统怎么接进剧情"的机制（分支本身极简）。
// 运行时宿主把 GalleryStore 注入后，Background 切换自动解锁 CG、每个 End 自动
// 记录结局——作者只需在关键节点放不同背景/立绘、给结局 End，画廊自动填充；
// 存档由引擎 16 槽系统提供，剧情里无需任何代码。
Project make_gallery_save_template();

// 选项影响结局模板：演示"选项直接决定走向"这种最直白的分支——不加数值、
// 不累积，三个选项各自通向独立展开的结局。与多结局模板（数值累积+阈值分流）
// 相对：那个教"选择有累积后果"，这个教"选项即岔路"。
Project make_choice_branching_template();

} // namespace gal::ir
