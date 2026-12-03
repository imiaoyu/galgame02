// 核心层测试：不依赖 ImGui / SDL3 / Skia，验证面板框架的底层契约。
#include "gal/core/json.h"
#include "gal/editor/core/command_bus.h"
#include "gal/editor/core/action_commands.h"
#include "gal/editor/core/character_commands.h"
#include "gal/editor/core/node_commands.h"
#include "gal/editor/core/scene_ops.h"
#include "gal/editor/core/selection.h"
#include "gal/editor/core/set_field_command.h"
#include "gal/editor/core/ui_edit_session.h"
#include "gal/editor/core/ui_layout_command.h"
#include "gal/editor/panel/panel_registry.h"
#include "gal/editor/ui/expression.h"
#include "gal/editor/ui/inspector_model.h"
#include "gal/editor/ui_imgui/node_link_edit.h"
#include "gal/game/game_settings.h"
#include "gal/game/read_marks.h"
#include "gal/ir/field_meta.h"
#include "gal/ir/ir_document.h"
#include "gal/ir/references.h"
#include "gal/ir/validation.h"
#include "gal/ui/theme.h"
#include "gal/ui/ui_layout.h"
#include "gal/util/string_util.h"

#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace {

int g_failures = 0;
int g_checks = 0;

void check(bool condition, const char* expression, const char* file, int line) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::printf("FAIL %s:%d  %s\n", file, line, expression);
    }
}

#define CHECK(expr) check((expr), #expr, __FILE__, __LINE__)

// ---------------------------------------------------------------------------

class TestCommand : public gal::editor::core::Command {
public:
    TestCommand(int* counter, int delta, std::string key = {})
        : counter_(counter), delta_(delta), key_(std::move(key)) {}

    std::string label() const override { return "test"; }
    bool execute() override {
        *counter_ += delta_;
        return true;
    }
    bool undo() override {
        *counter_ -= delta_;
        return true;
    }
    bool merge_with(const gal::editor::core::Command& next) override {
        const auto* other = dynamic_cast<const TestCommand*>(&next);
        if (other == nullptr || other->key_ != key_) return false;
        delta_ += other->delta_;
        return true;
    }
    std::string merge_key() const override { return key_; }

private:
    int* counter_;
    int delta_;
    std::string key_;
};

class TestEditable : public gal::editor::core::IEditable {
public:
    std::string type_name() const override { return "Demo"; }
    // 可写句柄是 get/set 而不是返回 Value*：IR 里字段是 std::string / int，
    // 造不出稳定的 Value* 引用，返回裸指针只能骗过编译器、写不回去。
    bool get_field(const std::string& field_name, gal::ir::Value* out) const override {
        if (out == nullptr) return false;
        const auto it = fields.find(field_name);
        if (it == fields.end()) return false;
        *out = it->second;
        return true;
    }
    bool set_field(const std::string& field_name, const gal::ir::Value& value) override {
        const auto it = fields.find(field_name);
        if (it == fields.end()) return false;
        it->second = value;
        return true;
    }
    std::map<std::string, gal::ir::Value> fields;
};

class DemoPanel : public gal::editor::panel::Panel {
public:
    gal::editor::panel::PanelId id() const override { return gal::editor::panel::PanelId::Inspector; }
    std::string_view title() const override { return "属性"; }
    void draw(gal::editor::core::AppContext&) override { ++draw_count; }
    int draw_count = 0;
};

gal::ir::ComponentMeta build_meta() {
    gal::ir::ComponentMeta meta;
    meta.type_name = "Demo";

    gal::ir::FieldMeta text;
    text.name = "text";
    text.label = "对白";
    text.type.kind = gal::ir::FieldType::LocalizedText;
    text.group = "内容";
    text.order = 10;
    text.multiline = true;
    meta.fields.push_back(text);

    gal::ir::FieldMeta vertical;
    vertical.name = "vertical";
    vertical.label = "竖排";
    vertical.type.kind = gal::ir::FieldType::Bool;
    vertical.group = "排版";
    vertical.order = 20;
    meta.fields.push_back(vertical);

    gal::ir::FieldMeta delay;
    delay.name = "delay_ms";
    delay.label = "打字间隔";
    delay.type.kind = gal::ir::FieldType::Float;
    delay.group = "排版";
    delay.order = 30;
    delay.enable_if = "vertical == false";
    meta.fields.push_back(delay);

    gal::ir::FieldMeta hidden;
    hidden.name = "debug_only";
    hidden.label = "调试";
    hidden.type.kind = gal::ir::FieldType::String;
    hidden.group = "调试";
    hidden.order = 10;
    hidden.visible_if = "vertical == true";
    meta.fields.push_back(hidden);

    gal::ir::FieldMeta fade;
    fade.name = "fade";
    fade.label = "淡入";
    fade.type.kind = gal::ir::FieldType::Enum;
    fade.group = "演出";
    fade.order = 10;
    fade.enum_values = {"none", "fade_in"};
    meta.fields.push_back(fade);

    return meta;
}

void test_json() {
    gal::core::Json root;
    std::string error;
    const std::string text = R"({"version":2,"name":"dark","nested":{"a":[1,2,3],"b":"x"}})";
    CHECK(gal::core::JsonParser::parse(text, &root, &error));
    CHECK(root.find("version") != nullptr);
    CHECK(root.find("version")->as_number() == 2.0);
    CHECK(root.find("name")->as_string() == "dark");
    CHECK(root.find("nested") != nullptr);
    CHECK(root.find("nested")->find("b")->as_string() == "x");

    gal::core::Json bad;
    std::string bad_error;
    CHECK(!gal::core::JsonParser::parse("{\"a\":}", &bad, &bad_error));
    CHECK(!bad_error.empty());

    CHECK(!gal::core::JsonParser::parse("{} trailing", &bad, &bad_error));

    // 回归：double 以 max_digits10 序列化，存盘再读回精度不丢失
    const double precise = 0.12345678901234567;
    const std::string dumped = gal::core::json_dump(gal::core::Json::from_number(precise));
    gal::core::Json restored_number;
    std::string precise_error;
    CHECK(gal::core::JsonParser::parse(dumped, &restored_number, &precise_error));
    CHECK(restored_number.as_number() == precise);

    // 回归：代理对 \ud83d\ude00（😀）应合成为 4 字节 UTF-8，而不是截断的 3 字节序列
    gal::core::Json emoji;
    std::string emoji_error;
    CHECK(gal::core::JsonParser::parse("\"\\ud83d\\ude00\"", &emoji, &emoji_error));
    const std::string emoji_utf8 = emoji.as_string();
    CHECK(emoji_utf8.size() == 4);
    // 直接用字节字面量比较：char(0xF0) 这类窄化强转会被 MSVC 报 C4310。
    CHECK(emoji_utf8 == std::string("\xF0\x9F\x98\x80"));
}

void test_theme() {
    const gal::ui::Theme dark = gal::ui::Theme::builtin_dark();
    const gal::ui::Theme light = gal::ui::Theme::builtin_light();

    const gal::ui::Theme sweet = gal::ui::Theme::builtin_sweet();

    CHECK(dark.name == "dark");
    CHECK(light.name == "light");
    CHECK(sweet.name == "sweet");
    CHECK(dark.color(gal::ui::ThemeColor::BgPanel) != light.color(gal::ui::ThemeColor::BgPanel));
    CHECK(sweet.color(gal::ui::ThemeColor::BgPanel) != dark.color(gal::ui::ThemeColor::BgPanel));

    // token 名与枚举一一对应
    for (int i = 0; i < static_cast<int>(gal::ui::ThemeColor::Count); ++i) {
        const auto token = static_cast<gal::ui::ThemeColor>(i);
        const std::string name = gal::ui::token_name(token);
        CHECK(!name.empty() && name != "unknown");
        CHECK(gal::ui::token_from_name(name) == token);
    }

    // 序列化往返：颜色与全部非颜色参数都要能回来
    gal::ui::Theme restored;
    std::string error;
    CHECK(restored.load_json(dark.to_json(), &error));
    CHECK(restored.space_xl == dark.space_xl);
    CHECK(restored.font_family_mono == dark.font_family_mono);
    CHECK(restored.font_size_md == dark.font_size_md);
    CHECK(restored.motion_normal_ms == dark.motion_normal_ms);
    CHECK(restored.icon_size_md == dark.icon_size_md);
    CHECK(restored.radius_lg == dark.radius_lg);
    CHECK(restored.color(gal::ui::ThemeColor::AccentPrimary) ==
          dark.color(gal::ui::ThemeColor::AccentPrimary));

    // 未知 token 必须报错，不能静默吞掉
    CHECK(!restored.load_json("{\"colors\":{\"bg.nope\":\"#FFFFFF\"}}", &error));

    // 对比度：深色主题的正文必须达标
    const auto issues = dark.contrast_failures(4.5);
    for (const auto& issue : issues) {
        std::printf("  [对比度不足] %s / %s = %.2f\n",
                    gal::ui::token_name(issue.foreground),
                    gal::ui::token_name(issue.background),
                    issue.ratio);
    }
    CHECK(issues.empty());

    // 甜蜜女友风预设：文字/强调色对比度也要达标，且能完整序列化往返。
    gal::ui::Theme sweet_restored;
    CHECK(sweet_restored.load_json(sweet.to_json(), &error));
    CHECK(sweet_restored.color(gal::ui::ThemeColor::AccentPrimary) ==
          sweet.color(gal::ui::ThemeColor::AccentPrimary));
    CHECK(sweet.contrast_failures(4.5).empty());

    // Summer Pockets 风（海蓝）预设：存在、可往返、对比度达标、主色确为清爽青蓝。
    const gal::ui::Theme sp = gal::ui::Theme::builtin_summerpockets();
    CHECK(sp.name == "summerpockets");
    CHECK(sp.color(gal::ui::ThemeColor::BgPanel) != dark.color(gal::ui::ThemeColor::BgPanel));
    gal::ui::Theme sp_restored;
    CHECK(sp_restored.load_json(sp.to_json(), &error));
    CHECK(sp_restored.color(gal::ui::ThemeColor::AccentPrimary) ==
          sp.color(gal::ui::ThemeColor::AccentPrimary));
    CHECK(sp.contrast_failures(4.5).empty());
}

void test_command_bus() {
    gal::editor::core::CommandBus bus;
    int counter = 0;

    CHECK(bus.dispatch(std::make_unique<TestCommand>(&counter, 1)));
    CHECK(counter == 1);
    CHECK(bus.can_undo());
    CHECK(!bus.can_redo());

    CHECK(bus.undo());
    CHECK(counter == 0);
    CHECK(bus.can_redo());

    CHECK(bus.redo());
    CHECK(counter == 1);

    // 相同 merge_key 的连续命令合并成一条历史
    bus.dispatch(std::make_unique<TestCommand>(&counter, 1, "slider"));
    bus.dispatch(std::make_unique<TestCommand>(&counter, 1, "slider"));
    CHECK(counter == 3);
    CHECK(bus.history_size() == 2); // 第一条独立命令 + 合并后的一条
    bus.undo();
    CHECK(counter == 1); // 一次撤销回到合并前的值
    bus.undo();
    CHECK(counter == 0);

    // 不同 merge_key 不合并
    bus.clear_history();
    bus.dispatch(std::make_unique<TestCommand>(&counter, 1, "a"));
    bus.dispatch(std::make_unique<TestCommand>(&counter, 1, "b"));
    CHECK(bus.history_size() == 2);
}

void test_set_field_command() {
    TestEditable target;
    target.fields["font_size"] = gal::ir::Value(12.0);

    gal::editor::core::CommandBus bus;
    CHECK(bus.dispatch(std::make_unique<gal::editor::core::SetFieldCommand>(
        &target, "font_size", gal::ir::Value(24.0))));
    CHECK(target.fields["font_size"].as_float() == 24.0);

    CHECK(bus.undo());
    CHECK(target.fields["font_size"].as_float() == 12.0);

    CHECK(bus.redo());
    CHECK(target.fields["font_size"].as_float() == 24.0);

    // 不存在的字段必须执行失败，且不污染历史
    const std::size_t before = bus.history_size();
    CHECK(!bus.dispatch(std::make_unique<gal::editor::core::SetFieldCommand>(
        &target, "missing", gal::ir::Value(1.0))));
    CHECK(bus.history_size() == before);
}

// 剧情编辑命令化：数值/选项/条件分支/标题都要能撤销。
// 这里覆盖审查指出的三个盲区：Condition 真假分支字段映射、中间删除后的撤销顺序、
// Sprite 数值字段（原用例在 node_02 找 Sprite，而它没有 Sprite，断言从未执行）。
void test_dialogue_commands() {
    using namespace gal::editor::core;
    gal::ir::Project project = gal::ir::make_sample_project();
    gal::ir::Scene* scene = project.find_scene("main");
    CHECK(scene != nullptr);
    if (scene == nullptr) return;

    CommandBus bus;

    // ---- 选项：文本 / 目标 / 增删 ----
    const std::string choice_node = "node_02";
    const gal::ir::Node* node = scene->find_node(choice_node);
    CHECK(node != nullptr);
    if (node == nullptr) return;
    std::size_t choice_index = 0;
    bool has_choice = false;
    for (std::size_t i = 0; i < node->actions.size(); ++i) {
        if (node->actions[i].type == gal::ir::ActionType::Choice) {
            choice_index = i;
            has_choice = true;
            break;
        }
    }
    CHECK(has_choice);
    if (!has_choice) return;
    CHECK(!node->actions[choice_index].choices.empty());
    if (node->actions[choice_index].choices.empty()) return;

    const std::string original_text = node->actions[choice_index].choices[0].text;
    const std::string original_target = node->actions[choice_index].choices[0].target_node;

    CHECK(bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        scene, choice_node, choice_index, 0, ChoiceField::Text, "改过的选项")));
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].text == "改过的选项");
    CHECK(bus.undo());
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].text == original_text);
    CHECK(bus.redo());
    // redo 必须真的写回终态（只 CHECK(redo()) 是空断言）
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].text == "改过的选项");
    CHECK(bus.undo());

    CHECK(bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        scene, choice_node, choice_index, 0, ChoiceField::TargetNode, "node_05")));
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].target_node == "node_05");
    CHECK(bus.undo());
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].target_node ==
          original_target);

    const std::size_t count_before = scene->find_node(choice_node)->actions[choice_index].choices.size();
    CHECK(bus.dispatch(std::make_unique<AddChoiceCommand>(scene, choice_node, choice_index)));
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices.size() == count_before + 1);
    CHECK(bus.undo());
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices.size() == count_before);

    // 中间删除后再撤销：顺序必须原样还原（LIFO）
    const std::string first_text = scene->find_node(choice_node)->actions[choice_index].choices[0].text;
    CHECK(bus.dispatch(std::make_unique<RemoveChoiceCommand>(scene, choice_node, choice_index, 0)));
    CHECK(bus.dispatch(std::make_unique<RemoveChoiceCommand>(scene, choice_node, choice_index, 0)));
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices.size() == count_before - 2);
    CHECK(bus.undo());
    CHECK(bus.undo());
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices.size() == count_before);
    CHECK(scene->find_node(choice_node)->actions[choice_index].choices[0].text == first_text);

    // ---- Condition 的真/假分支必须写各自的成员，不能污染 target_node ----
    const std::string cond_node = "node_04";
    const gal::ir::Node* cond_n = scene->find_node(cond_node);
    CHECK(cond_n != nullptr);
    if (cond_n != nullptr) {
        std::size_t cond_index = 0;
        bool has_cond = false;
        for (std::size_t i = 0; i < cond_n->actions.size(); ++i) {
            if (cond_n->actions[i].type == gal::ir::ActionType::Condition) {
                cond_index = i;
                has_cond = true;
                break;
            }
        }
        CHECK(has_cond);
        if (has_cond) {
            const std::string old_target = cond_n->actions[cond_index].target_node;
            const std::string old_true = cond_n->actions[cond_index].true_node;
            const std::string old_false = cond_n->actions[cond_index].false_node;
            CHECK(bus.dispatch(std::make_unique<SetActionFieldCommand>(
                scene, cond_node, cond_index, ActionField::TrueNode, "node_03")));
            CHECK(scene->find_node(cond_node)->actions[cond_index].true_node == "node_03");
            // 关键断言：不允许写到 target_node
            CHECK(scene->find_node(cond_node)->actions[cond_index].target_node == old_target);
            CHECK(scene->find_node(cond_node)->actions[cond_index].false_node == old_false);
            CHECK(bus.undo());
            CHECK(scene->find_node(cond_node)->actions[cond_index].true_node == old_true);

            CHECK(bus.dispatch(std::make_unique<SetActionFieldCommand>(
                scene, cond_node, cond_index, ActionField::FalseNode, "node_03")));
            CHECK(scene->find_node(cond_node)->actions[cond_index].false_node == "node_03");
            CHECK(scene->find_node(cond_node)->actions[cond_index].true_node == old_true);
            CHECK(bus.undo());
            CHECK(scene->find_node(cond_node)->actions[cond_index].false_node == old_false);
        }
    }

    // ---- Sprite 数值字段：node_01 才有 Sprite ----
    const std::string sprite_node = "node_01";
    const gal::ir::Node* sn = scene->find_node(sprite_node);
    CHECK(sn != nullptr);
    if (sn != nullptr) {
        std::size_t sprite_index = 0;
        bool has_sprite = false;
        for (std::size_t i = 0; i < sn->actions.size(); ++i) {
            if (sn->actions[i].type == gal::ir::ActionType::Sprite) {
                sprite_index = i;
                has_sprite = true;
                break;
            }
        }
        CHECK(has_sprite);
        if (has_sprite) {
            const double old_fade = scene->find_node(sprite_node)->actions[sprite_index].fade_ms;
            CHECK(bus.dispatch(std::make_unique<SetActionNumberCommand>(
                scene, sprite_node, sprite_index, NumberField::FadeMs, 900.0)));
            CHECK(scene->find_node(sprite_node)->actions[sprite_index].fade_ms == 900.0);
            CHECK(bus.undo());
            CHECK(scene->find_node(sprite_node)->actions[sprite_index].fade_ms == old_fade);
        }
    }

    // ---- 节点标题 ----
    const std::string old_title = scene->find_node(choice_node)->title;
    CHECK(bus.dispatch(std::make_unique<SetNodeTitleCommand>(scene, choice_node, "新标题")));
    CHECK(scene->find_node(choice_node)->title == "新标题");
    CHECK(bus.undo());
    CHECK(scene->find_node(choice_node)->title == old_title);

    // ---- 失效定位：失败而不是崩溃 ----
    CHECK(!bus.dispatch(std::make_unique<SetChoiceFieldCommand>(
        scene, "no_such_node", 0, 0, ChoiceField::Text, "x")));
    CHECK(!bus.dispatch(std::make_unique<RemoveChoiceCommand>(scene, choice_node, 999, 0)));
    CHECK(!bus.dispatch(std::make_unique<SetActionNumberCommand>(
        scene, choice_node, 999, NumberField::DurationMs, 1.0)));
    CHECK(!bus.dispatch(std::make_unique<SetNodeTitleCommand>(scene, "no_such_node", "x")));
}

void test_selection() {
    gal::editor::core::SelectionModel selection;
    CHECK(selection.empty());
    CHECK(selection.active() == gal::editor::core::kInvalidEntity);

    selection.set_single(7);
    CHECK(selection.size() == 1);
    CHECK(selection.contains(7));
    CHECK(selection.active() == 7);

    selection.toggle(9);
    CHECK(selection.size() == 2);
    CHECK(selection.active() == 9);

    selection.toggle(7);
    CHECK(selection.size() == 1);
    CHECK(!selection.contains(7));

    selection.clear();
    CHECK(selection.empty());
    CHECK(selection.active() == gal::editor::core::kInvalidEntity);
}

void test_panel_registry() {
    gal::editor::panel::PanelRegistry registry;
    auto panel = std::make_unique<DemoPanel>();
    DemoPanel* raw = panel.get();
    registry.add(std::move(panel),
                 gal::editor::panel::DockArea{gal::editor::panel::PanelId::Inspector,
                                              gal::editor::panel::DockSlot::Right, 0.3f});

    CHECK(registry.size() == 1);
    CHECK(registry.find(gal::editor::panel::PanelId::Inspector) == raw);
    CHECK(registry.find(gal::editor::panel::PanelId::Console) == nullptr);
    CHECK(raw->area().slot == gal::editor::panel::DockSlot::Right);
    CHECK(raw->visible());
    CHECK(registry.visible_panels().size() == 1);
}

void test_expression() {
    gal::editor::ui::ExpressionScope scope;
    scope.set_bool("vertical", true);
    scope.set_number("font_size", 24.0);
    scope.set_string("speaker", "hikari");

    gal::editor::ui::SimpleEvaluator evaluator;
    bool result = false;

    CHECK(evaluator.evaluate("true", scope, &result) && result);
    CHECK(evaluator.evaluate("false", scope, &result) && !result);

    CHECK(evaluator.evaluate("vertical", scope, &result) && result);
    CHECK(evaluator.evaluate("vertical == false", scope, &result) && !result);
    CHECK(evaluator.evaluate("vertical == true", scope, &result) && result);
    CHECK(evaluator.evaluate("speaker == \"hikari\"", scope, &result) && result);
    CHECK(evaluator.evaluate("speaker == \"other\"", scope, &result) && !result);

    // A-03 完整化：大小比较、算术、布尔、括号、内置函数现已支持。
    CHECK(evaluator.evaluate("font_size > 12", scope, &result) && result);   // 24 > 12
    CHECK(evaluator.evaluate("font_size < 12", scope, &result) && !result);  // 24 < 12
    CHECK(evaluator.evaluate("font_size >= 24", scope, &result) && result);  // 边界
    CHECK(evaluator.evaluate("font_size + 6 == 30", scope, &result) && result); // 算术
    CHECK(evaluator.evaluate("vertical && font_size > 12", scope, &result) && result); // 布尔与
    CHECK(evaluator.evaluate("!vertical", scope, &result) && !result);       // 逻辑非
    CHECK(evaluator.evaluate("(font_size - 4) * 2 == 40", scope, &result) && result); // 括号
    CHECK(evaluator.evaluate("max(font_size, 100) == 100", scope, &result) && result); // 内置函数

    // 未知字段：缺失变量参与比较，按"不相等"求值成功（不再是含糊的保守真）
    CHECK(evaluator.evaluate("missing == 1", scope, &result) && !result);

    // 真正无法求值（语法错误）仍保守为真
    CHECK(!evaluator.evaluate("font_size >=", scope, &result)); // 缺右操作数
    CHECK(result);

    // 深度守卫：超过 kMaxParseDepth 的深嵌套表达式应报"嵌套过深"并失败，
    // 而不是无限递归栈溢出打崩程序（表达式来自不可信的工程 JSON）。
    {
        const std::string deep = std::string(500, '(') + "true" + std::string(500, ')');
        CHECK(!evaluator.evaluate(deep, scope, &result)); // 超深：求值失败
        CHECK(result);                                    // 失败时保守为真
        // 浅嵌套（正常范围）仍正常求值
        CHECK(evaluator.evaluate("((true))", scope, &result) && result);
    }
}

void test_inspector_model() {
    gal::ir::MetaRegistry registry;
    registry.add(build_meta());

    gal::editor::ui::SimpleEvaluator evaluator;
    gal::editor::ui::InspectorModelBuilder builder(registry, evaluator);

    gal::editor::ui::ComponentView view;
    view.type_name = "Demo";
    view.fields["text"] = gal::ir::Value(std::string("你好"));
    view.fields["vertical"] = gal::ir::Value(false);
    view.fields["delay_ms"] = gal::ir::Value(20.0);
    view.fields["fade"] = gal::ir::Value(std::string("none"));

    const auto model = builder.build({view});
    CHECK(model.total_fields == 5);
    // vertical == false：delay_ms 的 enable_if 成立 → 可用；debug_only 的 visible_if 不成立 → 隐藏
    CHECK(model.shown_fields == 4);

    bool found_delay = false;
    bool found_debug = false;
    for (const auto& row : model.rows) {
        if (row.meta->name == "delay_ms") {
            found_delay = true;
            CHECK(row.enabled == true);
            CHECK(row.drawer == "float");
        }
        if (row.meta->name == "debug_only") {
            found_debug = true;
        }
        if (row.meta->name == "text") {
            CHECK(row.drawer == "localized_text"); // 自定义 drawer 优先于类型推导
        }
        if (row.meta->name == "fade") {
            CHECK(row.drawer == "enum");
        }
    }
    CHECK(found_delay);
    CHECK(!found_debug);

    // vertical == true：delay_ms 变为不可用，debug_only 变为可见
    gal::editor::ui::ComponentView vertical_view = view;
    vertical_view.fields["vertical"] = gal::ir::Value(true);
    const auto flipped = builder.build({vertical_view});
    CHECK(flipped.shown_fields == 5);
    for (const auto& row : flipped.rows) {
        if (row.meta->name == "delay_ms") {
            CHECK(row.enabled == false);
        }
        if (row.meta->name == "debug_only") {
            CHECK(row.visible == true);
        }
    }

    // 搜索过滤
    const auto filtered = builder.build({view}, "fade");
    CHECK(filtered.shown_fields == 1);
    CHECK(filtered.rows[0].meta->name == "fade");

    // 多选取值不一致 -> mixed
    gal::editor::ui::ComponentView other = view;
    other.fields["fade"] = gal::ir::Value(std::string("fade_in"));
    const auto multi = builder.build({view, other});
    bool mixed = false;
    for (const auto& row : multi.rows) {
        if (row.meta->name == "fade") mixed = row.mixed;
    }
    CHECK(mixed);

    // 空选区返回空模型
    const auto empty = builder.build({});
    CHECK(empty.rows.empty());
    CHECK(empty.total_fields == 0);
}

void test_meta_registry_ordering() {
    gal::ir::MetaRegistry registry;
    gal::ir::ComponentMeta meta;
    meta.type_name = "Ordered";

    for (const auto& pair : std::vector<std::pair<std::string, int>>{{"c", 30}, {"a", 10}, {"b", 20}}) {
        gal::ir::FieldMeta field;
        field.name = pair.first;
        field.group = "G";
        field.order = pair.second;
        meta.fields.push_back(field);
    }
    registry.add(std::move(meta));

    const auto* found = registry.find("Ordered");
    CHECK(found != nullptr);
    CHECK(found->fields.size() == 3);
    CHECK(found->fields[0].name == "a");
    CHECK(found->fields[1].name == "b");
    CHECK(found->fields[2].name == "c");
    CHECK(found->find("b") != nullptr);
    CHECK(found->find("zzz") == nullptr);
}

} // namespace

void test_ir_document() {
    gal::ir::Project project = gal::ir::make_sample_project();
    CHECK(project.name == "樱花下的约定");
    CHECK(project.entry_scene == "main");
    CHECK(project.scenes.size() == 1);
    const auto& scene = project.scenes.front();
    CHECK(scene.nodes.size() == 6);
    CHECK(scene.entry_node == "node_01");

    // 验证示例结构：分支 / 条件 / 资源引用都在
    const gal::ir::Node* n2 = scene.find_node("node_02");
    CHECK(n2 != nullptr);
    CHECK(n2 != nullptr && n2->actions.back().type == gal::ir::ActionType::Choice);
    CHECK(n2 != nullptr && n2->actions.back().choices.size() == 2);
    const gal::ir::Node* n4 = scene.find_node("node_04");
    CHECK(n4 != nullptr);
    CHECK(n4 != nullptr && n4->actions.back().type == gal::ir::ActionType::Condition);
    CHECK(n4 != nullptr && n4->actions.back().true_node == "node_05");

    // JSON 往返：所有字段无损
    const std::string json = gal::ir::project_to_json(project);
    CHECK(json.find("galgame-ir") != std::string::npos);
    CHECK(json.find("affection") != std::string::npos);
    CHECK(json.find("答应她") != std::string::npos);

    gal::ir::Project restored;
    std::string error;
    CHECK(gal::ir::project_from_json(json, &restored, &error));
    CHECK(error.empty());
    CHECK(restored.name == project.name);
    CHECK(restored.scenes.size() == project.scenes.size());
    CHECK(restored.initial_variables["affection"] == "0");
    CHECK(restored.resources.size() == project.resources.size());
    const auto& rscene = restored.scenes.front();
    CHECK(rscene.nodes.size() == 6);
    CHECK(rscene.find_node("node_02") != nullptr);
    CHECK(rscene.find_node("node_02")->actions.back().choices[1].target_node == "node_04");
    CHECK(rscene.find_node("node_04")->actions.back().expression == "affection >= 1");
    CHECK(rscene.find_node("node_01")->actions[4].speaker == "主人公");

    // 损坏 JSON 必须报错而非静默吞掉
    gal::ir::Project bad;
    CHECK(!gal::ir::project_from_json("{not json", &bad, &error));
    CHECK(!error.empty());
}

// 节点引用 / 工程校验 / 场景操作 / 节点命令：本次新增能力的核心契约。
void test_editor_ops() {
    using namespace gal;
    namespace ecore = gal::editor::core;

    // ---- 引用工具：计数 / 定位 / 清空 / 重定向 ----
    ir::Project project = ir::make_sample_project();
    {
        ir::Scene& scene = project.scenes.front();
        CHECK(ir::count_references(scene, "node_03") == 1); // node_02 的选项
        CHECK(ir::count_references(scene, "node_05") == 1); // node_04 的条件真分支
        CHECK(ir::count_references(scene, "node_01") == 0); // 入口节点没人指
        CHECK(static_cast<int>(ir::find_references(scene, "node_04").size()) == 1);

        // 清空 -> 计数归零 -> 按记录的位置原样写回
        const auto refs = ir::find_references(scene, "node_04");
        CHECK(!refs.empty());
        if (!refs.empty()) {
            ir::clear_references(scene, "node_04");
            CHECK(ir::count_references(scene, "node_04") == 0);
            CHECK(ir::set_reference(scene, refs.front(), "node_04"));
            CHECK(ir::count_references(scene, "node_04") == 1);
        }

        // 重定向：node_03 -> node_05，计数随之转移
        CHECK(ir::retarget_references(scene, "node_03", "node_05"));
        CHECK(ir::count_references(scene, "node_03") == 0);
        CHECK(ir::count_references(scene, "node_05") == 2);
    }

    // ---- 校验器 ----
    {
        ir::ValidationOptions options;
        options.check_resource_files = false; // 单测不依赖 assets 目录

        ir::Project sample = ir::make_sample_project();
        const ir::ValidationReport clean = ir::validate_project(sample, options);
        CHECK(clean.ok());
        CHECK(clean.errors == 0);

        // 跳转指向不存在的节点 -> 错误
        ir::Project broken = ir::make_sample_project();
        ir::Action bad_jump;
        bad_jump.type = ir::ActionType::Jump;
        bad_jump.target_node = "node_missing";
        broken.scenes.front().nodes[0].actions.push_back(bad_jump);
        const ir::ValidationReport broken_report = ir::validate_project(broken, options);
        CHECK(!broken_report.ok());
        CHECK(broken_report.errors >= 1);

        // 孤立节点 -> 警告（不是错误：仍可运行，只是玩家到不了）
        ir::Project orphaned = ir::make_sample_project();
        ir::Node orphan;
        orphan.id = "node_99";
        orphan.title = "孤岛节点";
        ir::Action end_action;
        end_action.type = ir::ActionType::End;
        orphan.actions.push_back(end_action);
        orphaned.scenes.front().nodes.push_back(orphan);
        const ir::ValidationReport orphan_report = ir::validate_project(orphaned, options);
        CHECK(orphan_report.ok());
        CHECK(orphan_report.warnings >= 1);

        // 空场景 -> 错误
        ir::Project empty;
        const ir::ValidationReport empty_report = ir::validate_project(empty, options);
        CHECK(!empty_report.ok());
    }

    // ---- 场景操作 ----
    {
        ir::Project sample = ir::make_sample_project();
        ecore::AppContext context;

        CHECK(ecore::active_scene(sample, context) == &sample.scenes.front()); // 回退到入口场景
        CHECK(ecore::next_node_id(sample.scenes.front()) == "node_07");
        CHECK(ecore::next_scene_id(sample) == "scene_01");

        std::size_t index = 0;
        CHECK(ecore::entity_to_node_index(ecore::node_entity(2), &index));
        CHECK(index == 2);
        CHECK(!ecore::entity_to_node_index(ecore::kInvalidEntity, &index));

        CHECK(ecore::select_node(sample, context, "main", "node_03"));
        CHECK(context.selection.active() == 3);
        CHECK(ecore::selected_node(sample, context) != nullptr);
        CHECK(ecore::selected_node(sample, context)->id == "node_03");

        // 新节点默认值：id 递增、指令类型对、槽位有默认
        const ir::Node sprite_node =
            ecore::make_node(ir::ActionType::Sprite, sample.scenes.front(), 10.0f, 20.0f);
        CHECK(sprite_node.id == "node_07");
        CHECK(sprite_node.editor_x == 10.0f);
        CHECK(sprite_node.actions.size() == 1);
        CHECK(sprite_node.actions[0].type == ir::ActionType::Sprite);
        CHECK(sprite_node.actions[0].slot == "right");

        // 新增指令必须插在收口指令之前，否则永远执行不到
        {
            ir::Node node;
            node.id = "node_x";
            ir::Action say;
            ir::Action end;
            end.type = ir::ActionType::End;
            node.actions = {say, end};
            CHECK(ecore::action_append_position(node) == 1);

            ir::Node plain;
            CHECK(ecore::action_append_position(plain) == 0);
        }
    }

    // ---- 选区稳定性：节点增删 / 撤销后选区仍指向同一 node_id ----
    // 节点图选中态已改为按 node_id 选中（core::select_node）与比对
    // （core::selected_node_id），与工程树 / 校验面板 / Inspector 同一口径。
    // 这里在 core 层验证：下标因增删而漂移后，按 id 解析的选区不漂。
    {
        ir::Project sample = ir::make_sample_project();
        ecore::AppContext context;
        ir::Scene& scene = sample.scenes.front();
        ecore::CommandBus bus;

        // 按 node_id 选中 node_03
        CHECK(ecore::select_node(sample, context, scene.id, "node_03"));
        CHECK(ecore::selected_node_id(sample, context) == "node_03");

        // 删除 node_03 之前的 node_01：node_03 下标前移一位，但按 id 解析仍是 node_03。
        CHECK(scene.nodes[0].id == "node_01");
        CHECK(bus.dispatch(std::make_unique<ecore::RemoveNodeCommand>(
            &scene, 0, &context.selection, true)));
        CHECK(ecore::selected_node_id(sample, context) == "node_03");

        // 撤销删除：node_01 回到下标 0，node_03 回到原下标，选区仍指向 node_03。
        CHECK(bus.undo());
        CHECK(ecore::selected_node_id(sample, context) == "node_03");

        // 重新按 id 选中，再删除 node_03 之后的节点：node_03 下标不变，选区不漂。
        CHECK(ecore::select_node(sample, context, scene.id, "node_03"));
        const std::size_t last = scene.nodes.size() - 1;
        CHECK(bus.dispatch(std::make_unique<ecore::RemoveNodeCommand>(
            &scene, last, &context.selection, false)));
        CHECK(ecore::selected_node_id(sample, context) == "node_03");
    }

    // ---- 节点命令：新增 / 删除（含引用清理）/ 移动 + 撤销 ----
    {
        ir::Project sample = ir::make_sample_project();
        ir::Scene& scene = sample.scenes.front();
        ecore::SelectionModel selection;
        ecore::CommandBus bus;
        const std::size_t before = scene.nodes.size();

        const ir::Node node = ecore::make_node(ir::ActionType::Say, scene, 5.0f, 6.0f);
        CHECK(bus.dispatch(std::make_unique<ecore::AddNodeCommand>(&scene, node, &selection)));
        CHECK(scene.nodes.size() == before + 1);
        CHECK(scene.nodes.back().editor_x == 5.0f);
        CHECK(selection.active() == static_cast<ecore::EntityId>(before + 1));
        CHECK(bus.undo());
        CHECK(scene.nodes.size() == before);

        // 删除带引用的节点：清理引用 -> 撤销后引用原样恢复
        const std::size_t target = 2; // node_03
        CHECK(ir::count_references(scene, scene.nodes[target].id, static_cast<int>(target)) == 1);
        CHECK(bus.dispatch(std::make_unique<ecore::RemoveNodeCommand>(
            &scene, target, &selection, true)));
        CHECK(scene.nodes.size() == before - 1);
        CHECK(ir::count_references(scene, "node_03") == 0);
        CHECK(bus.undo());
        CHECK(scene.nodes.size() == before);
        CHECK(scene.nodes[target].id == "node_03");
        CHECK(ir::count_references(scene, "node_03") == 1);

        // 移动：执行加偏移，撤销精确还原
        const float original_x = scene.nodes[0].editor_x;
        const float original_y = scene.nodes[0].editor_y;
        CHECK(bus.dispatch(std::make_unique<ecore::MoveNodeCommand>(&scene, 0, 12.5f, -3.0f)));
        CHECK(scene.nodes[0].editor_x == original_x + 12.5f);
        CHECK(scene.nodes[0].editor_y == original_y - 3.0f);
        CHECK(bus.undo());
        CHECK(scene.nodes[0].editor_x == original_x);
        CHECK(scene.nodes[0].editor_y == original_y);

        // 引用者在被删节点"之后"：撤销时下标必须补偿，否则引用会写到别的节点上。
        {
            ir::Node tail;
            tail.id = "node_07";
            tail.title = "尾部跳转";
            ir::Action tail_jump;
            tail_jump.type = ir::ActionType::Jump;
            tail_jump.target_node = "node_03";
            tail.actions.push_back(tail_jump);
            scene.nodes.push_back(tail);
            const std::size_t tail_index = scene.nodes.size() - 1;
            CHECK(static_cast<int>(tail_index) > static_cast<int>(target));

            CHECK(bus.dispatch(std::make_unique<ecore::RemoveNodeCommand>(
                &scene, target, &selection, true)));
            CHECK(ir::count_references(scene, "node_03") == 0);
            CHECK(bus.undo());
            const ir::Node& restored_tail = scene.nodes[tail_index];
            CHECK(restored_tail.id == "node_07");
            CHECK(restored_tail.actions[0].target_node == "node_03");
            // 相邻节点（原 node_04）的引用不能被误写
            CHECK(scene.nodes[3].id == "node_04");
            CHECK(scene.nodes[3].actions.back().true_node == "node_05");
            scene.nodes.pop_back();
        }
    }

    // ---- 字符串工具 ----
    CHECK(util::contains_case_insensitive("Background image/Roof.jpg", "roof"));
    CHECK(!util::contains_case_insensitive("abc", "abcd"));
    CHECK(util::contains_case_insensitive("樱花下的约定", "樱花"));
    CHECK(util::utf8_truncate("樱花下的约定", 2) == "樱花");
}


void test_game_settings() {
    // 越界值一律夹回合法区间：手工改 JSON 是玩家会做的事。
    gal::game::GameSettings settings;
    settings.bgm_volume = 1.6f;
    settings.text_speed_cps = 3.0f;
    settings.auto_delay_sec = 99.0f;
    settings.clamp();
    CHECK(settings.bgm_volume == 1.0f);
    CHECK(settings.text_speed_cps == 10.0f);
    CHECK(settings.auto_delay_sec == 5.0f);

    settings.bgm_volume = 0.35f;
    settings.skip_unread = true;
    const gal::game::GameSettings round = gal::game::GameSettings::from_json(settings.to_json());
    CHECK(round.bgm_volume == 0.35f);
    CHECK(round.skip_unread);
    CHECK(round.text_speed_cps == 10.0f);

    // 字段缺失回落默认值，坏 JSON 不抛异常而是给默认
    const gal::game::GameSettings partial =
        gal::game::GameSettings::from_json("{\"bgm_volume\":0.5}");
    CHECK(partial.bgm_volume == 0.5f);
    CHECK(partial.voice_volume == gal::game::GameSettings{}.voice_volume);
    const gal::game::GameSettings broken = gal::game::GameSettings::from_json("]not json[");
    CHECK(broken.bgm_volume == gal::game::GameSettings{}.bgm_volume);
}

void test_action_commands() {
    namespace ecore = gal::editor::core;

    gal::ir::Project project = gal::ir::make_sample_project();
    gal::ir::Scene& scene = project.scenes.front();
    gal::ir::Node& node = scene.nodes.front();
    const std::string node_id = node.id;
    const std::size_t original_size = node.actions.size();

    ecore::CommandBus bus;

    // 追加 + 撤销
    gal::ir::Action added;
    added.type = gal::ir::ActionType::Wait;
    added.duration_ms = 300.0;
    CHECK(bus.dispatch(std::make_unique<ecore::AppendActionCommand>(
        &scene, node_id, added, node.actions.size())));
    CHECK(node.actions.size() == original_size + 1);
    CHECK(node.actions.back().type == gal::ir::ActionType::Wait);
    CHECK(bus.undo());
    CHECK(node.actions.size() == original_size);

    // 改字段 + 撤销（必须回到编辑前的整串文本，而不是退一个字）
    const std::string original_text = node.actions[0].text;
    CHECK(bus.dispatch(std::make_unique<ecore::SetActionFieldCommand>(
        &scene, node_id, 0, ecore::ActionField::Text, "改写后的对白")));
    CHECK(node.actions[0].text == "改写后的对白");
    CHECK(bus.undo());
    CHECK(node.actions[0].text == original_text);

    // 连续输入合并为一条：一次撤销回到最初
    CHECK(bus.dispatch(std::make_unique<ecore::SetActionFieldCommand>(
        &scene, node_id, 0, ecore::ActionField::Text, "多")));
    CHECK(bus.dispatch(std::make_unique<ecore::SetActionFieldCommand>(
        &scene, node_id, 0, ecore::ActionField::Text, "多行")));
    CHECK(node.actions[0].text == "多行");
    CHECK(bus.undo());
    CHECK(node.actions[0].text == original_text);

    // 删除 + 撤销原样恢复
    const gal::ir::Action before_remove = node.actions[0];
    CHECK(bus.dispatch(std::make_unique<ecore::RemoveActionCommand>(&scene, node_id, 0)));
    CHECK(node.actions.size() == original_size - 1);
    CHECK(bus.undo());
    CHECK(node.actions.size() == original_size);
    CHECK(node.actions[0].type == before_remove.type);
    CHECK(node.actions[0].text == before_remove.text);

    // 移动 + 撤销
    if (node.actions.size() >= 2) {
        const gal::ir::ActionType first = node.actions[0].type;
        const gal::ir::ActionType second = node.actions[1].type;
        CHECK(bus.dispatch(std::make_unique<ecore::MoveActionCommand>(&scene, node_id, 0, 1)));
        CHECK(node.actions[0].type == second);
        CHECK(node.actions[1].type == first);
        CHECK(bus.undo());
        CHECK(node.actions[0].type == first);
    }

    // 节点不存在时安全失败（命令按 id 定位，不持有 Node*）
    gal::ir::Scene empty_scene;
    ecore::CommandBus other_bus;
    CHECK(!other_bus.dispatch(std::make_unique<ecore::AppendActionCommand>(
        &empty_scene, "missing", added, 0)));
}

// ---------------------------------------------------------------------------
// 节点图画布「拖拽建连」的共享语义：出口列表、字段回写、无引用节点补 Jump。
// 画布交互（node_graph_panel.cpp）与这里共用同一份 out_slots / dispatch_node_link_target，
// 所以单测锁住的语义就是作者在画布上连线的语义。
// ---------------------------------------------------------------------------
void test_node_link_edit() {
    namespace ecore = gal::editor::core;
    namespace nl = gal::editor::ui_imgui;

    gal::ir::Project project = gal::ir::make_sample_project();
    gal::ir::Scene& scene = project.scenes.front();

    // ---- 出口列表：语义只由 ir::for_each_node_ref 的字段划分决定 ----
    const gal::ir::Node* n1 = scene.find_node("node_01");
    const gal::ir::Node* n2 = scene.find_node("node_02");
    const gal::ir::Node* n4 = scene.find_node("node_04");
    CHECK(n1 != nullptr && n2 != nullptr && n4 != nullptr);
    if (n1 == nullptr || n2 == nullptr || n4 == nullptr) return;

    // 纯 Say 节点没有可跳转字段 -> 无出口，画布上从默认出口拖线会补 Jump。
    // （node_01 虽是入口，但结尾带 jump("node_02")，所以另造一个纯对白节点来验证。）
    {
        gal::ir::Node pure_say;
        pure_say.id = "node_pure";
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        pure_say.actions.push_back(say);
        CHECK(nl::out_slots(pure_say).empty());
    }
    // Condition -> 真 / 假两个口
    const std::vector<nl::NodeOutPort> cond_slots = nl::out_slots(*n4);
    CHECK(cond_slots.size() == 2);
    CHECK(cond_slots[0].kind == gal::ir::NodeRefKind::BranchTrue);
    CHECK(cond_slots[1].kind == gal::ir::NodeRefKind::BranchFalse);
    CHECK(!cond_slots[0].is_choice);
    // Choice -> 每个选项一个口
    std::size_t choice_action = 0;
    for (std::size_t i = 0; i < n2->actions.size(); ++i) {
        if (n2->actions[i].type == gal::ir::ActionType::Choice) choice_action = i;
    }
    const std::vector<nl::NodeOutPort> choice_slots = nl::out_slots(*n2);
    CHECK(choice_slots.size() == n2->actions[choice_action].choices.size());
    for (std::size_t c = 0; c < choice_slots.size(); ++c) {
        CHECK(choice_slots[c].is_choice);
        CHECK(choice_slots[c].choice_index == c);
        CHECK(choice_slots[c].kind == gal::ir::NodeRefKind::Choice);
    }
    // 标签可读（区分多选项 / 真假分支）
    CHECK(nl::out_slot_label(*n4, cond_slots[0]) == "真分支");
    CHECK(nl::out_slot_label(*n4, cond_slots[1]) == "假分支");
    CHECK(nl::out_slot_label(*n2, choice_slots[0]).find("选项") == 0);
    CHECK(nl::action_has_out_ref(gal::ir::ActionType::Jump));
    CHECK(nl::action_has_out_ref(gal::ir::ActionType::Condition));
    CHECK(nl::action_has_out_ref(gal::ir::ActionType::Choice));
    CHECK(!nl::action_has_out_ref(gal::ir::ActionType::Say));

    // ---- 回写：Condition 真假分支写各自成员，互不污染 ----
    ecore::CommandBus bus;
    CHECK(nl::dispatch_node_link_target(bus, &scene, "node_04", cond_slots[0], "node_03"));
    CHECK(scene.find_node("node_04")->actions.back().true_node == "node_03");
    CHECK(bus.undo());
    CHECK(scene.find_node("node_04")->actions.back().true_node == "node_05");
    CHECK(bus.redo());
    CHECK(scene.find_node("node_04")->actions.back().true_node == "node_03");
    bus.clear_history();
    CHECK(nl::dispatch_node_link_target(bus, &scene, "node_04", cond_slots[1], "node_03"));
    CHECK(scene.find_node("node_04")->actions.back().false_node == "node_03");
    CHECK(scene.find_node("node_04")->actions.back().true_node == "node_03"); // 互不污染
    CHECK(bus.undo());
    CHECK(scene.find_node("node_04")->actions.back().false_node == "node_06");
    bus.clear_history();

    // ---- 选项目标走 SetChoiceFieldCommand ----
    const nl::NodeOutPort& cs = choice_slots[0];
    CHECK(cs.is_choice);
    const std::string old_choice_target =
        scene.find_node("node_02")->actions[choice_action].choices[0].target_node;
    CHECK(nl::dispatch_node_link_target(bus, &scene, "node_02", cs, "node_05"));
    CHECK(scene.find_node("node_02")->actions[choice_action].choices[0].target_node == "node_05");
    CHECK(bus.undo());
    CHECK(scene.find_node("node_02")->actions[choice_action].choices[0].target_node ==
          old_choice_target);

    // 幂等：连到已连的同一个节点不再产生历史
    const std::size_t hist_before = bus.history_size();
    CHECK(!nl::dispatch_node_link_target(bus, &scene, "node_04", cond_slots[0], "node_03"));
    CHECK(bus.history_size() == hist_before);
    // 自连被拒绝
    CHECK(!nl::dispatch_node_link_target(bus, &scene, "node_04", cond_slots[0], "node_04"));
    // 空目标 / 未知节点 / 越界定位安全失败
    CHECK(!nl::dispatch_node_link_target(bus, &scene, "node_04", cond_slots[0], ""));
    CHECK(!nl::dispatch_node_link_target(bus, &scene, "nope", cond_slots[0], "node_03"));
    nl::NodeOutPort bad_slot;
    bad_slot.action_index = 999;
    CHECK(!nl::dispatch_node_link_target(bus, &scene, "node_04", bad_slot, "node_03"));
    // 空场景指针
    CHECK(!nl::dispatch_node_link_target(bus, nullptr, "node_04", cond_slots[0], "node_03"));

    // ---- 无引用节点：补一条默认 Jump，插在收口指令之前 ----
    // 用一个干净的小工程：源节点只有 Say + End，没有任何可跳转字段。
    {
        gal::ir::Project tail_project;
        gal::ir::Scene& tail_scene = tail_project.scenes.emplace_back();
        tail_scene.id = "tail";
        gal::ir::Node source;
        source.id = "node_src";
        source.title = "纯对白节点";
        gal::ir::Action say;
        say.type = gal::ir::ActionType::Say;
        gal::ir::Action end;
        end.type = gal::ir::ActionType::End;
        source.actions = {say, end};
        tail_scene.nodes.push_back(source);

        gal::ir::Node dst;
        dst.id = "node_dst";
        tail_scene.nodes.push_back(dst);

        ecore::CommandBus tail_bus;
        gal::ir::Action jump = nl::auto_append_jump_action();
        CHECK(jump.type == gal::ir::ActionType::Jump);
        CHECK(jump.target_node.empty());
        const std::size_t pos = ecore::action_append_position(tail_scene.nodes[0]);
        CHECK(pos == 1); // 插在 End 之前，运行时才执行得到
        CHECK(tail_bus.dispatch(
            std::make_unique<ecore::AppendActionCommand>(&tail_scene, "node_src", jump, pos)));
        nl::NodeOutPort slot;
        slot.action_index = pos;
        slot.kind = gal::ir::NodeRefKind::Jump;
        CHECK(nl::dispatch_node_link_target(tail_bus, &tail_scene, "node_src", slot, "node_dst"));
        CHECK(tail_scene.nodes[0].actions.size() == 3);
        CHECK(tail_scene.nodes[0].actions[pos].type == gal::ir::ActionType::Jump);
        CHECK(tail_scene.nodes[0].actions[pos].target_node == "node_dst");
        CHECK(tail_bus.undo()); // 撤销写目标
        CHECK(tail_scene.nodes[0].actions[pos].target_node.empty());
        CHECK(tail_bus.undo()); // 撤销补 Jump
        CHECK(tail_scene.nodes[0].actions.size() == 2);
        // redo 全程可重做
        CHECK(tail_bus.redo());
        CHECK(tail_bus.redo());
        CHECK(tail_scene.nodes[0].actions.size() == 3);
        CHECK(tail_scene.nodes[0].actions[pos].target_node == "node_dst");
    }
}

// UI 布局：默认值、JSON 降级、数值收敛、几何解算、颜色与校验。
// 内置 UI 套装：切换后排版/可见性/列数都要整套跟着变，
// 且 preset 字段能进 JSON 再读回来（否则重开工程就"忘了自己是谁"）。
void test_ui_presets() {
    CHECK(gal::ui::ui_presets().size() >= 2);
    CHECK(gal::ui::find_ui_preset("summer_pockets") != nullptr);
    CHECK(gal::ui::find_ui_preset("classic") != nullptr);
    CHECK(gal::ui::find_ui_preset("nope") == nullptr);
    CHECK(gal::ui::normalize_ui_preset("nope") == "summer_pockets");
    CHECK(gal::ui::normalize_ui_preset("classic") == "classic");

    const gal::ui::UiLayout sp = gal::ui::UiLayout::preset_layout("summer_pockets");
    const gal::ui::UiLayout classic = gal::ui::UiLayout::preset_layout("classic");
    CHECK(sp.preset == "summer_pockets");
    CHECK(classic.preset == "classic");

    // SP：无底板、右侧竖列可见、存档页 5 列。
    const gal::ui::UiElement& sp_box = sp.element_or_default(gal::ui::ui_ids::kDialogueBox);
    CHECK(sp_box.style.fill_alpha == 0.0f);
    CHECK(sp.element_or_default(gal::ui::ui_ids::kHudRail).visible);
    CHECK(sp.screen_or_default(gal::ui::screen_ids::kSave).columns == 5);

    // 经典：圆角+描边底板、右侧竖列隐藏、存档页 4 列、功能栏在右上。
    const gal::ui::UiElement& c_box = classic.element_or_default(gal::ui::ui_ids::kDialogueBox);
    CHECK(c_box.style.border_width > 0.0f);
    CHECK(c_box.style.radius_px > 0.0f);
    CHECK(c_box.style.fill_alpha > 0.5f);
    CHECK(!classic.element_or_default(gal::ui::ui_ids::kHudRail).visible);
    CHECK(classic.screen_or_default(gal::ui::screen_ids::kSave).columns == 4);
    CHECK(classic.element_or_default(gal::ui::ui_ids::kHudQuickbar).anchor ==
          gal::ui::UiAnchor::TopRight);

    // JSON 往返保留 preset（否则切完套装重开工程会退回默认）。
    gal::ui::UiLayout round = classic;
    std::string err;
    const std::string text = round.to_json();
    gal::ui::UiLayout back;
    CHECK(back.from_json(text, &err));
    CHECK(back.preset == "classic");
    CHECK(back.screen_or_default(gal::ui::screen_ids::kSave).columns == 4);
    CHECK(err.empty());

    // 老工程没有 preset 字段：按当前默认处理，不报错。
    gal::ui::UiLayout legacy;
    CHECK(legacy.from_json("{\"version\":1,\"name\":\"x\"}", &err));
    CHECK(legacy.preset == "summer_pockets");
}

void test_ui_layout() {
    namespace ui = gal::ui;

    // 容差 1e-3 像素：0.91f*1280 这类运算在 float 下会有 ~1e-4 的表示误差，
    // 用 1e-4 会随机压线失败（不是逻辑错误）。像素级比较 0.001px 已经足够严格。
    auto near = [](float a, float b) { return std::fabs(a - b) <= 1e-3f; };
    auto same_rect = [&](const ui::UiRect& a, const ui::UiRect& b) {
        return near(a.x, b.x) && near(a.y, b.y) && near(a.w, b.w) && near(a.h, b.h);
    };
    auto same_style = [&](const ui::UiStyle& a, const ui::UiStyle& b) {
        return a.fill_token == b.fill_token && a.fill_rgba == b.fill_rgba &&
               near(a.fill_alpha, b.fill_alpha) && a.border_token == b.border_token &&
               a.border_rgba == b.border_rgba && near(a.border_width, b.border_width) &&
               near(a.border_alpha, b.border_alpha) && a.text_token == b.text_token &&
               a.text_rgba == b.text_rgba && near(a.text_alpha, b.text_alpha) &&
               a.hover_token == b.hover_token && a.hover_rgba == b.hover_rgba &&
               near(a.radius_px, b.radius_px) && near(a.padding_x, b.padding_x) &&
               near(a.padding_y, b.padding_y) && near(a.opacity, b.opacity) &&
               a.image == b.image && near(a.slice_l, b.slice_l) && near(a.slice_r, b.slice_r) &&
               near(a.slice_t, b.slice_t) && near(a.slice_b, b.slice_b) &&
               near(a.image_alpha, b.image_alpha) &&
               near(a.text_outline_px, b.text_outline_px) &&
               near(a.text_shadow_px, b.text_shadow_px) &&
               a.text_shadow_rgba == b.text_shadow_rgba;
    };
    auto has_keyword = [](const std::vector<std::string>& issues, const char* keyword) {
        for (const auto& text : issues) {
            if (text.find(keyword) != std::string::npos) return true;
        }
        return false;
    };

    // ---- 1. 默认布局顺序、镜头常量、JSON 往返 ----
    const ui::UiLayout layout = ui::UiLayout::default_layout();
    CHECK(layout.version == 2);
    CHECK(layout.name == "default");
    CHECK(layout.elements.size() == 12);
    const char* expected_ids[] = {ui::ui_ids::kDialogueBox, ui::ui_ids::kNameBox,
                                  ui::ui_ids::kDialogueText, ui::ui_ids::kAdvanceHint,
                                  ui::ui_ids::kChoiceList};
    for (std::size_t i = 0; i < layout.elements.size() && i < 5; ++i) {
        CHECK(layout.elements[i].id == expected_ids[i]);
    }
    CHECK(!layout.elements[0].locked);
    CHECK(layout.elements[3].locked);
    // Summer Pockets 新默认：参考图没有底板，填充全透明 + 无圆角无边框。
    CHECK(near(layout.elements[0].style.fill_alpha, 0.0f));
    CHECK(layout.elements[0].style.border_width == 0.0f);
    CHECK(layout.elements[0].style.radius_px == 0.0f);
    CHECK(layout.elements[2].style.border_width == 0.0f);
    CHECK(layout.elements[2].line_spacing == 1.45f);
    // 实测参考：条带高 43、间距 30（720p 基准）。
    CHECK(layout.elements[4].item_height == 43.0f);
    CHECK(layout.elements[4].item_gap == 30.0f);
    CHECK(layout.elements[4].grow == ui::UiGrow::Up);
    CHECK(layout.elements[4].anchor == ui::UiAnchor::BottomCenter);
    CHECK(layout.elements[4].text_align == ui::UiTextAlign::Center);

    ui::UiLayout round;
    std::string error;
    CHECK(round.from_json(layout.to_json(), &error));
    CHECK(error.empty());
    CHECK(round.version == layout.version);
    CHECK(round.name == layout.name);
    CHECK(round.elements.size() == layout.elements.size());
    for (std::size_t i = 0; i < layout.elements.size() && i < round.elements.size(); ++i) {
        const auto& a = layout.elements[i];
        const auto& b = round.elements[i];
        CHECK(a.id == b.id);
        CHECK(a.label == b.label);
        CHECK(a.anchor == b.anchor);
        CHECK(a.text_align == b.text_align);
        CHECK(a.grow == b.grow);
        CHECK(a.locked == b.locked);
        CHECK(same_rect(a.rect, b.rect));
        CHECK(same_style(a.style, b.style));
        CHECK(near(a.font_size, b.font_size));
        CHECK(near(a.line_spacing, b.line_spacing));
        CHECK(near(a.item_height, b.item_height));
        CHECK(near(a.item_gap, b.item_gap));
    }

    // 删除中间元素后补齐：默认顺序稳定，已有值不被覆盖
    ui::UiLayout pruned = layout;
    pruned.elements.erase(pruned.elements.begin() + 2);
    pruned.ensure_defaults();
    CHECK(pruned.elements.size() == 12);
    CHECK(pruned.elements[2].id == ui::ui_ids::kDialogueText);
    CHECK(same_rect(pruned.elements[2].rect, layout.elements[2].rect));
    pruned.reset_element(ui::ui_ids::kDialogueBox);
    CHECK(same_style(pruned.elements[0].style, layout.elements[0].style));
    pruned.elements[0].rect.x = 0.5f;
    pruned.reset_to_default();
    CHECK(same_rect(pruned.elements[0].rect, layout.elements[0].rect));
    CHECK(pruned.element_or_default("no.such.element").label.empty());
    CHECK(pruned.element_or_default("no.such.element").style.border_width == 0.0f);

    CHECK(layout.elements[5].id == gal::ui::ui_ids::kHudQuickbar);
    CHECK(layout.elements.back().id == gal::ui::ui_ids::kBacklogWindow);

    // ---- 2. 空 / 非法 / 旧版本 JSON：安全降级，失败不清空原对象 ----
    ui::UiLayout guarded = layout;
    guarded.name = "keep-me";
    CHECK(!guarded.from_json("", &error));
    CHECK(!error.empty());
    CHECK(error.find("ui:") == 0);
    CHECK(guarded.name == "keep-me");
    CHECK(guarded.elements.size() == 12);

    CHECK(!guarded.from_json("]not json[", &error));
    CHECK(guarded.name == "keep-me");
    CHECK(guarded.elements.size() == 12);

    CHECK(!guarded.from_json("{\"elements\":42}", &error));
    CHECK(guarded.name == "keep-me");
    CHECK(guarded.elements.size() == 12);

    ui::UiLayout empty_object;
    CHECK(empty_object.from_json("{}", &error));
    CHECK(error.empty());
    CHECK(empty_object.elements.size() == 12);
    CHECK(empty_object.version == 2);

    ui::UiLayout old_version;
    CHECK(old_version.from_json("{\"version\":1}", &error));
    CHECK(old_version.elements.size() == 12);

    // 元素缺字段：从该 id 的默认值补齐
    ui::UiLayout partial;
    CHECK(partial.from_json("{\"elements\":[{\"id\":\"dialogue.box\"}]}", &error));
    CHECK(partial.elements.size() == 1);
    CHECK(same_rect(partial.elements[0].rect, layout.elements[0].rect));
    CHECK(same_style(partial.elements[0].style, layout.elements[0].style));

    // ---- 3. clamp 收敛越界值 ----
    ui::UiLayout wild = layout;
    ui::UiElement& wild_box = wild.elements[0];
    wild_box.rect.x = -99.0f;
    wild_box.rect.y = 99.0f;
    wild_box.rect.w = -5.0f;
    wild_box.rect.h = 9.0f;
    wild_box.style.opacity = 9.0f;
    wild_box.style.fill_alpha = -1.0f;
    wild_box.style.padding_x = 9999.0f;
    wild_box.font_size = 9999.0f;
    wild_box.line_spacing = 99.0f;
    wild_box.item_height = -3.0f;
    wild_box.item_gap = -4.0f;
    wild.clamp();
    CHECK(wild_box.rect.x >= -2.0f && wild_box.rect.x <= 2.0f);
    CHECK(wild_box.rect.y >= -2.0f && wild_box.rect.y <= 2.0f);
    CHECK(wild_box.rect.w >= 0.0f && wild_box.rect.w <= 2.0f);
    CHECK(wild_box.rect.h >= 0.0f && wild_box.rect.h <= 2.0f);
    CHECK(wild_box.rect.x + wild_box.rect.w <= 2.0f + 1e-5f);
    CHECK(wild_box.rect.y + wild_box.rect.h <= 2.0f + 1e-5f);
    CHECK(wild_box.style.opacity == 1.0f);
    CHECK(wild_box.style.fill_alpha == 0.0f);
    CHECK(wild_box.style.padding_x == 400.0f);
    CHECK(wild_box.font_size == 200.0f);
    CHECK(near(wild_box.line_spacing, 3.0f));
    CHECK(wild_box.item_height == 0.0f);
    CHECK(wild_box.item_gap == 0.0f);

    // ---- 4. resolve_rect 三种 anchor ----
    const ui::PixelRect box_rect =
        ui::resolve_rect(layout.element_or_default(ui::ui_ids::kDialogueBox), 1280.0f, 720.0f);
    CHECK(near(box_rect.x, 25.6f));    // 0.02 * 1280
    CHECK(near(box_rect.y, 471.6f));   // 0.655 * 720
    CHECK(near(box_rect.w, 1228.8f));  // 0.96 * 1280，几乎全宽
    CHECK(near(box_rect.h, 248.4f));   // 0.345 * 720

    ui::UiElement bottom;
    bottom.anchor = ui::UiAnchor::BottomCenter;
    bottom.rect = ui::UiRect{0.5f, 0.625f, 0.5f, 0.1f};
    const ui::PixelRect bottom_rect = ui::resolve_rect(bottom, 1280.0f, 720.0f);
    CHECK(near(bottom_rect.x, 320.0f));
    CHECK(near(bottom_rect.y, 378.0f)); // y 是底边 450，减去 h=72
    CHECK(near(bottom_rect.w, 640.0f));
    CHECK(near(bottom_rect.h, 72.0f));
    CHECK(near(bottom_rect.bottom(), 450.0f));

    const ui::PixelRect hint_rect = ui::resolve_rect(
        layout.element_or_default(ui::ui_ids::kAdvanceHint), 1280.0f, 720.0f);
    CHECK(near(hint_rect.x, 1126.4f));
    CHECK(near(hint_rect.y, 655.2f));
    CHECK(near(hint_rect.w, 38.4f));
    CHECK(near(hint_rect.h, 21.6f));
    CHECK(near(hint_rect.x + hint_rect.w * 0.5f, 0.895f * 1280.0f));
    CHECK(near(hint_rect.y + hint_rect.h * 0.5f, 0.925f * 720.0f));

    // ---- 功能栏：底部长条解算 + 按钮等分 ----
    {
        const gal::ui::UiElement& bar_el =
            layout.element_or_default(gal::ui::ui_ids::kHudQuickbar);
        const ui::PixelRect bar = ui::resolve_rect(bar_el, 1280.0f, 720.0f);
        // BottomCenter：底边贴舞台底缘（1.0 * 720），水平居中，宽 0.60W。
        // 12 等分后中心距正好 0.05W，与参考图实测一致。
        CHECK(near(bar.x, (0.5f - 0.30f) * 1280.0f));
        CHECK(near(bar.right(), (0.5f + 0.30f) * 1280.0f));
        CHECK(near(bar.w, 0.60f * 1280.0f));
        CHECK(near(bar.h, 0.085f * 720.0f));

        const int count = ui::hud_button_count();
        CHECK(count == 12);
        const ui::PixelRect b0 = ui::hud_button_rect(bar_el, 1280.0f, 720.0f, 0, count);
        const ui::PixelRect b_last =
            ui::hud_button_rect(bar_el, 1280.0f, 720.0f, count - 1, count);
        CHECK(b0.w > 0.0f);
        CHECK(b_last.right() <= bar.right() - ui::scale_px(bar_el.style.padding_x, 720.0f) +
                                    1e-3f);
        CHECK(b0.x >= bar.x);
        // 逐个按钮：纵向不出胶囊、横向与相邻按钮不重叠（原断言只比 b0 和最后一个，恒真）
        for (int i = 0; i < count; ++i) {
            const ui::PixelRect cur = ui::hud_button_rect(bar_el, 1280.0f, 720.0f, i, count);
            CHECK(cur.y >= bar.y - 1e-3f);
            CHECK(cur.bottom() <= bar.bottom() + 1e-3f);
            CHECK(cur.h > 1.0f);
            if (i + 1 < count) {
                const ui::PixelRect next =
                    ui::hud_button_rect(bar_el, 1280.0f, 720.0f, i + 1, count);
                CHECK(cur.right() <= next.x + 1e-3f);
            }
        }
        // 内边距很大时按钮仍然完整落在胶囊内（纵向不再复用 padding_x）
        ui::UiLayout padded = layout;
        if (ui::UiElement* el = padded.find(ui::ui_ids::kHudQuickbar)) {
            el->style.padding_x = 40.0f;
            const ui::PixelRect p = ui::hud_button_rect(*el, 1280.0f, 720.0f, 0, count);
            const ui::PixelRect pbar = ui::resolve_rect(*el, 1280.0f, 720.0f);
            CHECK(p.h > 1.0f);
            CHECK(p.y >= pbar.y);
            CHECK(p.bottom() <= pbar.bottom());
        }
        // 越界与非法参数返回空矩形
        CHECK(ui::hud_button_rect(bar_el, 1280.0f, 720.0f, count, count).w == 0.0f);
        CHECK(ui::hud_button_rect(bar_el, 1280.0f, 720.0f, -1, count).w == 0.0f);
        CHECK(ui::hud_button_rect(bar_el, 1280.0f, 720.0f, 0, 0).w == 0.0f);
        // 文案与尺寸辅助函数
        // 12 项与参考图底部功能栏一一对应（Q.SAVE..LOCK 顺序）。
        CHECK(ui::hud_button_count() == 12);
        CHECK(std::string(ui::hud_button_label(0)) == "快速存档");
        CHECK(std::string(ui::hud_button_label(4)) == "返回");
        CHECK(std::string(ui::hud_button_label(11)) == "隐藏");
        CHECK(std::string(ui::hud_button_label(12)).empty());
        CHECK(ui::rail_button_count() == 4);
        CHECK(std::string(ui::rail_button_label(0)) == "关闭");
        CHECK(std::string(ui::rail_button_label(3)) == "锁定");
        CHECK(std::string(ui::rail_button_label(4)).empty());
        CHECK(ui::advance_tip_size(layout.element_or_default(ui::ui_ids::kAdvanceHint), 1280.0f,
                                   720.0f) > 6.0f);

        // ---- 右列几何：4 等分、右缘 0.985W、内容宽度不压推进提示 ----
        const gal::ui::UiElement& rail_el =
            layout.element_or_default(gal::ui::ui_ids::kHudRail);
        const ui::PixelRect rail_px = ui::resolve_rect(rail_el, 1280.0f, 720.0f);
        CHECK(near(rail_px.right(), 0.985f * 1280.0f));
        CHECK(near(rail_px.x, (0.985f - 0.062f) * 1280.0f));
        CHECK(ui::rail_button_count() == 4);
        const ui::PixelRect r0 = ui::rail_button_rect(rail_el, 1280.0f, 720.0f, 0, 4);
        const ui::PixelRect r3 = ui::rail_button_rect(rail_el, 1280.0f, 720.0f, 3, 4);
        CHECK(near(r0.h, 136.8f / 4.0f));
        CHECK(near(r3.bottom(), rail_px.bottom()));
        CHECK(near(r3.y, r0.y + 3.0f * r0.h));
        // 推进提示的蝴蝶不能被右列命中区吃掉（点继续 -> 误开记录，阻断级回归）。
        const ui::PixelRect hint_px =
            ui::resolve_rect(layout.element_or_default(ui::ui_ids::kAdvanceHint), 1280.0f,
                             720.0f);
        CHECK(hint_px.right() <= rail_px.x);
    }

    // w=0 表示按文字自适应：不猜尺寸
    const ui::PixelRect name_rect =
        ui::resolve_rect(layout.element_or_default(ui::ui_ids::kNameBox), 1280.0f, 720.0f);
    CHECK(name_rect.w == 0.0f);
    CHECK(near(name_rect.h, 32.4f)); // 0.045 * 720，细条

    // ---- 5. choice_item_rect：向上堆叠、间距等于 item_gap ----
    const ui::UiElement& choices = layout.element_or_default(ui::ui_ids::kChoiceList);
    const ui::PixelRect item0 = ui::choice_item_rect(choices, 1280.0f, 720.0f, 0, 3);
    const ui::PixelRect item1 = ui::choice_item_rect(choices, 1280.0f, 720.0f, 1, 3);
    const ui::PixelRect item2 = ui::choice_item_rect(choices, 1280.0f, 720.0f, 2, 3);
    CHECK(near(item0.x, 259.84f));      // 0.5*1280 - 0.594*1280/2
    CHECK(near(item0.w, 760.32f));      // 0.594 * 1280，实测条带宽度
    CHECK(near(item0.h, 43.0f));
    CHECK(near(item0.bottom(), 413.28f)); // 第 0 项贴 list 底边（0.574 * 720）
    CHECK(near(item1.y, 297.28f));        // (413.28 - 43) - 43 - 30
    CHECK(near(item2.y, 224.28f));        // 297.28 - 43 - 30
    CHECK(item2.y < item1.y && item1.y < item0.y);
    CHECK(near(item0.y - item1.bottom(), 30.0f)); // 相邻间距 == item_gap
    CHECK(near(item1.y - item2.bottom(), 30.0f));
    const ui::PixelRect beyond = ui::choice_item_rect(choices, 1280.0f, 720.0f, 3, 3);
    CHECK(beyond.w == 0.0f && beyond.h == 0.0f);

    // ---- 6. resolve_color：token / 显式色 / alpha*opacity ----
    const ui::Theme dark = ui::Theme::builtin_dark();
    const auto bg_panel = static_cast<int>(ui::ThemeColor::BgPanel);
    CHECK(ui::resolve_color(&dark, bg_panel, 0x11223344u, 1.0f, 1.0f) ==
          dark.color(ui::ThemeColor::BgPanel));
    CHECK(ui::resolve_color(nullptr, ui::UiStyle::kUseTokenNone, 0x11223344u, 1.0f, 1.0f) ==
          0x11223344u);
    // theme 为空时 token 模式退回显式色
    CHECK(ui::resolve_color(nullptr, bg_panel, 0x010203FFu, 1.0f, 1.0f) == 0x010203FFu);
    const std::uint32_t faded =
        ui::resolve_color(nullptr, ui::UiStyle::kUseTokenNone, 0x11223344u, 0.5f, 0.5f);
    CHECK((faded & 0xFFu) == 17u); // 0x44 * 0.5 * 0.5
    CHECK((faded & 0xFFFFFF00u) == 0x11223300u);
    CHECK(ui::resolve_color(nullptr, ui::UiStyle::kUseTokenNone, 0x11223344u, 1.0f, 0.0f) ==
          0x11223300u);
    CHECK(ui::resolve_color(nullptr, ui::UiStyle::kUseTokenNone, 0x00000000u, 1.0f, 1.0f) == 0u);

    for (int i = 0; i < static_cast<int>(ui::kThemeColorCount); ++i) {
        ui::ThemeColor token;
        CHECK(ui::theme_color_at(i, &token));
        CHECK(ui::theme_color_index(token) == i);
    }
    ui::ThemeColor overflow;
    CHECK(!ui::theme_color_at(-1, &overflow));
    CHECK(!ui::theme_color_at(static_cast<int>(ui::ThemeColor::Count), &overflow));
    CHECK(!ui::theme_color_at(0, nullptr));
    CHECK(ui::theme_color_index(ui::ThemeColor::Count) == -1);

    // ---- 7. validate：透明底板 / 选项组压住对话框 / id 重复 ----
    CHECK(layout.validate().empty());

    ui::UiLayout invisible = layout;
    if (ui::UiElement* hook = invisible.find(ui::ui_ids::kDialogueBox)) {
        hook->style.opacity = 0.0f;
    }
    const std::vector<std::string> invisible_issues = invisible.validate();
    CHECK(!invisible_issues.empty());
    CHECK(has_keyword(invisible_issues, "透明"));

    ui::UiLayout overlapping = layout;
    if (ui::UiElement* hook = overlapping.find(ui::ui_ids::kChoiceList)) {
        hook->rect.y = 0.9f; // 底边 648 > 对话框顶边 471.6
    }
    const std::vector<std::string> overlap_issues = overlapping.validate();
    CHECK(!overlap_issues.empty());
    CHECK(has_keyword(overlap_issues, "重叠"));

    ui::UiLayout duplicated = layout;
    duplicated.elements.push_back(layout.elements[0]);
    const std::vector<std::string> duplicate_issues = duplicated.validate();
    CHECK(!duplicate_issues.empty());
    CHECK(has_keyword(duplicate_issues, "重复"));

    ui::UiLayout negative = layout;
    negative.elements[0].rect.w = -0.1f;
    CHECK(!negative.validate().empty());

    // ---- 8. 健壮性：非有限数 / 坏元素隔离 / 颜色 alpha / 新增几何工具 ----

    // 8.1 JSON 里的 1e308 转成 float 就是 inf：read_number 必须当"没写"，
    //     否则 resolve_rect 会产出 inf 坐标，整块 UI 在 ImGui 里直接消失。
    ui::UiLayout inf_json;
    CHECK(inf_json.from_json(
        "{\"elements\":[{\"id\":\"dialogue.box\",\"rect\":{\"x\":1e308,\"y\":-1e308,"
        "\"w\":1e308,\"h\":1e308}}]}",
        &error));
    CHECK(inf_json.elements.size() == 1);
    {
        const ui::UiElement& box = inf_json.elements[0];
        CHECK(std::isfinite(box.rect.x));
        CHECK(std::isfinite(box.rect.y));
        CHECK(std::isfinite(box.rect.w));
        CHECK(std::isfinite(box.rect.h));
        CHECK(box.rect.x >= -2.0f && box.rect.x <= 2.0f);
        CHECK(box.rect.y >= -2.0f && box.rect.y <= 2.0f);
        CHECK(box.rect.w >= -2.0f && box.rect.w <= 2.0f);
        CHECK(box.rect.h >= -2.0f && box.rect.h <= 2.0f);
        // 强断言：inf 项没有被读进来，四个值都落回 dialogue.box 的默认 rect。
        // 如果 read_number 重新接受 inf，这里会变成 clamp 后的 0，而不是 0.02/0.655/0.96/0.345。
        CHECK(near(box.rect.x, 0.02f));
        CHECK(near(box.rect.y, 0.655f));
        CHECK(near(box.rect.w, 0.96f));
        CHECK(near(box.rect.h, 0.345f));
    }

    // 8.2 clamp 对 NaN 安全：非有限值归零（line_spacing 归 1.45），不能穿到绘制层。
    ui::UiLayout nan_layout = layout;
    ui::UiElement& nan_element = nan_layout.elements[0];
    nan_element.rect.w = std::numeric_limits<float>::quiet_NaN();
    nan_element.style.opacity = std::numeric_limits<float>::quiet_NaN();
    nan_element.item_height = std::numeric_limits<float>::quiet_NaN();
    nan_element.line_spacing = std::numeric_limits<float>::quiet_NaN();
    nan_layout.clamp();
    CHECK(std::isfinite(nan_element.rect.w));
    CHECK(std::isfinite(nan_element.style.opacity));
    CHECK(std::isfinite(nan_element.item_height));
    CHECK(std::isfinite(nan_element.line_spacing));
    CHECK(nan_element.rect.w == 0.0f);   // NaN -> 0
    CHECK(nan_element.item_height == 0.0f);
    CHECK(nan_element.style.opacity >= 0.0f && nan_element.style.opacity <= 1.0f);
    CHECK(nan_element.line_spacing >= 0.8f && nan_element.line_spacing <= 3.0f);
    CHECK(near(nan_element.line_spacing, 1.45f)); // NaN 用 line_spacing 的专用兜底，而不是 0

    // 8.3 坏元素隔离：第 2 个元素 id 写成数字，只跳过它，其余 4 个定制必须保留。
    ui::UiLayout isolated;
    std::string robust_error;
    CHECK(isolated.from_json(
        "{\"elements\":["
        "{\"id\":\"custom.a\",\"label\":\"保留A\"},"
        "{\"id\":42},"
        "{\"id\":\"custom.c\",\"label\":\"保留C\"},"
        "{\"id\":\"custom.d\",\"label\":\"保留D\"},"
        "{\"id\":\"custom.e\",\"label\":\"保留E\"}"
        "]}",
        &robust_error));
    CHECK(isolated.elements.size() == 4);
    {
        const char* kept_labels[] = {"保留A", "保留C", "保留D", "保留E"};
        for (const char* kept : kept_labels) {
            bool found = false;
            for (const auto& element : isolated.elements) {
                if (element.label == kept) {
                    found = true;
                    break;
                }
            }
            CHECK(found);
        }
    }
    CHECK(!robust_error.empty());
    CHECK(robust_error.find("跳过") != std::string::npos);

    // 8.4 全部元素都坏：等于没写，回退默认 5 元素，仍然算解析成功。
    ui::UiLayout all_bad;
    CHECK(all_bad.from_json("{\"elements\":[{\"id\":1},{\"id\":2}]}", &error));
    CHECK(all_bad.elements.size() == 12);

    // 8.5 六位色补 alpha 到最低字节（0xRRGGBBAA），不能是 0xFFRRGGBB。
    CHECK(ui::Theme::parse_color("#FF0000") == 0xFF0000FFu); // 红，不透明
    CHECK(ui::Theme::parse_color("#0000FF") == 0x0000FFFFu); // 蓝，不透明
    CHECK(ui::Theme::parse_color("#11223344") == 0x11223344u); // 八位原样
    // 显式色（token == -1）不再被改 alpha：输入什么就是什么。
    CHECK(ui::resolve_color(nullptr, -1, 0xFF0000FFu, 1.0f, 1.0f) == 0xFF0000FFu);

    // 8.6 auto_font_size：720p 时按比例后夹到上限，120p 时落到下限。
    CHECK(near(ui::auto_font_size(ui::ui_ids::kDialogueText, 720.0f), 30.0f)); // 33.1 -> 30
    CHECK(near(ui::auto_font_size(ui::ui_ids::kNameBox, 720.0f), 26.0f));      // 28.8 -> 26
    CHECK(near(ui::auto_font_size(ui::ui_ids::kChoiceList, 720.0f), 24.0f));  // 27.4 -> 24
    CHECK(near(ui::auto_font_size(ui::ui_ids::kDialogueText, 120.0f), 13.0f));
    CHECK(near(ui::auto_font_size(ui::ui_ids::kNameBox, 120.0f), 12.0f));
    CHECK(near(ui::auto_font_size(ui::ui_ids::kChoiceList, 120.0f), 12.0f));

    // 8.7 aligned_text_x：usable = box_w - 2*padding = 180。
    CHECK(near(ui::aligned_text_x(ui::UiTextAlign::Left, 100.0f, 200.0f, 50.0f, 10.0f),
               110.0f));
    CHECK(near(ui::aligned_text_x(ui::UiTextAlign::Center, 100.0f, 200.0f, 50.0f, 10.0f),
               175.0f));
    CHECK(near(ui::aligned_text_x(ui::UiTextAlign::Right, 100.0f, 200.0f, 50.0f, 10.0f),
               240.0f));

    // 8.8 element_visual_rect：列表返回所有按钮的并集，必须包住每一个按钮。
    const ui::UiElement& list_element = layout.element_or_default(ui::ui_ids::kChoiceList);
    const ui::PixelRect list_anchor = ui::resolve_rect(list_element, 1280.0f, 720.0f);
    const ui::PixelRect visual3 = ui::element_visual_rect(list_element, 1280.0f, 720.0f, 3);
    const ui::PixelRect first_item = ui::choice_item_rect(list_element, 1280.0f, 720.0f, 0, 3);
    const float item_h = ui::scale_px(list_element.item_height, 720.0f); // 43
    const float item_gap = ui::scale_px(list_element.item_gap, 720.0f);  // 30
    CHECK(near(visual3.h, 3.0f * item_h + 2.0f * item_gap)); // 3*43 + 2*30 = 189
    CHECK(near(visual3.bottom(), list_anchor.bottom()));     // 底边贴 list：413.28
    CHECK(near(visual3.x, first_item.x));                    // 左：259.84
    CHECK(near(visual3.right(), first_item.right()));        // 右：1020.16
    CHECK(near(visual3.h, 189.0f));                          // 写死数值，防比例被顺手改掉
    CHECK(near(visual3.bottom(), 413.28f));
    CHECK(near(visual3.x, 259.84f));
    CHECK(near(visual3.right(), 1020.16f));
    // 这条是拦住 R1 的核心：选中/命中框必须覆盖每个按钮，否则拖第一帧会整体上跳。
    for (int i = 0; i < 3; ++i) {
        const ui::PixelRect item = ui::choice_item_rect(list_element, 1280.0f, 720.0f, i, 3);
        CHECK(visual3.x <= item.x);
        CHECK(visual3.right() >= item.right());
        CHECK(visual3.y <= item.y);
        CHECK(visual3.bottom() >= item.bottom());
    }
    // list_count <= 0 退化为 resolve_rect（没有按钮时选框仍停在 list 自身）。
    const ui::PixelRect visual0 = ui::element_visual_rect(list_element, 1280.0f, 720.0f, 0);
    CHECK(near(visual0.x, list_anchor.x));
    CHECK(near(visual0.y, list_anchor.y));
    CHECK(near(visual0.w, list_anchor.w));
    CHECK(near(visual0.h, list_anchor.h));

    // 8.9 choice_item_rect 边界：没有按钮 / 下标越界都返回空矩形，不能返回半截宽度。
    const ui::PixelRect no_items_0 = ui::choice_item_rect(list_element, 1280.0f, 720.0f, 0, 0);
    const ui::PixelRect no_items_7 = ui::choice_item_rect(list_element, 1280.0f, 720.0f, 7, 0);
    const ui::PixelRect at_count = ui::choice_item_rect(list_element, 1280.0f, 720.0f, 3, 3);
    CHECK(no_items_0.w == 0.0f && no_items_0.h == 0.0f);
    CHECK(no_items_7.w == 0.0f && no_items_7.h == 0.0f);
    CHECK(at_count.w == 0.0f && at_count.h == 0.0f);

    // ---- 9. Summer Pockets 新默认：扁平样式触发的关键字段 + 布局合理性 ----
    {
        // 对话框 / 姓名 / 选项 / HUD 走新绘制分支的触发条件（radius 与 border 均为 0）；
        // 作者把任意一项改回正值时，运行时会退回旧观感（见 runtime_stage.cpp 分支）。
        const ui::UiElement& box_def = layout.element_or_default(ui::ui_ids::kDialogueBox);
        CHECK(box_def.style.radius_px == 0.0f && box_def.style.border_width == 0.0f);
        const ui::UiElement& name_def = layout.element_or_default(ui::ui_ids::kNameBox);
        CHECK(name_def.style.radius_px == 0.0f && name_def.style.border_width == 0.0f);
        CHECK(name_def.style.fill_token == ui::UiStyle::kUseTokenNone);
        CHECK(name_def.style.fill_rgba == 0x00000000u); // 无填充 -> 虚线下划线分支
        const ui::UiElement& hud_def = layout.element_or_default(ui::ui_ids::kHudQuickbar);
        CHECK(hud_def.style.radius_px == 0.0f && hud_def.style.border_width == 0.0f);
        CHECK(hud_def.style.fill_token == ui::UiStyle::kUseTokenNone);
        CHECK(hud_def.style.fill_rgba == 0x00000000u); // 无底板 -> 图标+文字分支
        CHECK(hud_def.anchor == ui::UiAnchor::BottomCenter);

        // 默认 choice.list（无序号前缀的新样式）布局合理：
        // 条带几乎全宽、文字居中、三项都落在舞台内且互不重叠。
        CHECK(choices.style.radius_px == 0.0f && choices.style.border_width == 0.0f);
        CHECK(choices.text_align == ui::UiTextAlign::Center);
        CHECK(item0.x >= 0.0f && item0.right() <= 1280.0f);
        CHECK(item0.right() - item0.x > 0.55f * 1280.0f); // 0.594W，与实测一致
        CHECK(item2.y >= 0.0f);
        CHECK(item2.bottom() < item1.y && item1.bottom() < item0.y);
    }

    // ---- 10. HUD 几何：新布局（底部长条）与旧布局（右上胶囊）都可解算 ----
    {
        const int hud_count = ui::hud_button_count();
        const ui::UiElement& new_bar = layout.element_or_default(ui::ui_ids::kHudQuickbar);
        const ui::PixelRect new_area = ui::resolve_rect(new_bar, 1280.0f, 720.0f);
        for (int i = 0; i < hud_count; ++i) {
            const ui::PixelRect cur =
                ui::hud_button_rect(new_bar, 1280.0f, 720.0f, i, hud_count);
            CHECK(cur.h > 1.0f);
            CHECK(cur.y >= new_area.y - 1e-3f);
            CHECK(cur.bottom() <= new_area.bottom() + 1e-3f);
        }
        // 作者把 HUD 配回旧胶囊样式后，同一套 hud_button_rect 依然成立。
        ui::UiLayout legacy_hud = layout;
        if (ui::UiElement* el = legacy_hud.find(ui::ui_ids::kHudQuickbar)) {
            el->anchor = ui::UiAnchor::TopRight;
            el->rect = ui::UiRect{0.985f, 0.028f, 0.335f, 0.052f};
            el->style.fill_token = static_cast<int>(ui::ThemeColor::BgPanel);
            el->style.fill_alpha = 150.0f / 255.0f;
            el->style.border_width = 1.0f;
            el->style.radius_px = 24.0f;
            const ui::PixelRect old_area = ui::resolve_rect(*el, 1280.0f, 720.0f);
            CHECK(near(old_area.right(), 0.985f * 1280.0f));
            for (int i = 0; i < hud_count; ++i) {
                const ui::PixelRect cur =
                    ui::hud_button_rect(*el, 1280.0f, 720.0f, i, hud_count);
                CHECK(cur.h > 1.0f);
                CHECK(cur.bottom() <= old_area.bottom() + 1e-3f);
            }
        }
    }
}

// 界面布局撤销：整份快照 + 合并语义。
// 这几条锁的是"一次拖动 = 一条历史""撤销回到操作之前"两个承诺，
// 只测 execute/undo 往返是不够的——合并时若把起点也换成第二次的 before，
// 撤销会停在"拖到一半"，肉眼几乎发现不了。
void test_ui_layout_command() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::EditUiLayoutCommand;

    gal::ir::Project project = gal::ir::make_sample_project();
    CommandBus bus;

    const gal::ui::UiLayout original = project.ui;
    const std::string original_json = original.to_json();

    gal::ui::UiLayout v1 = original;
    gal::ui::UiElement* box = v1.find(gal::ui::ui_ids::kDialogueBox);
    CHECK(box != nullptr);
    if (box != nullptr) box->rect.y = 0.50f;

    CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(
        &project, original, v1, "界面：移动「对话框」", "ui:move:dialogue.box")));
    CHECK(bus.history_size() == 1);
    CHECK(project.ui.to_json() == v1.to_json());
    CHECK(bus.undo_label() == "界面：移动「对话框」");

    CHECK(bus.undo());
    CHECK(project.ui.to_json() == original_json);
    CHECK(!bus.can_undo());

    CHECK(bus.redo());
    CHECK(project.ui.to_json() == v1.to_json());

    // 同 key 合并：终点吸收第二次，起点仍是第一次之前
    gal::ui::UiLayout v2 = v1;
    if (gal::ui::UiElement* b2 = v2.find(gal::ui::ui_ids::kDialogueBox)) b2->rect.y = 0.40f;
    CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(
        &project, v1, v2, "界面：移动「对话框」", "ui:move:dialogue.box")));
    CHECK(bus.history_size() == 1);
    CHECK(project.ui.to_json() == v2.to_json());
    CHECK(bus.undo());
    CHECK(project.ui.to_json() == original_json); // 回到拖动前，而不是拖到一半
    CHECK(bus.redo());
    CHECK(project.ui.to_json() == v2.to_json());

    // 不同 key 不合并
    gal::ui::UiLayout v3 = v2;
    if (gal::ui::UiElement* b3 = v3.find(gal::ui::ui_ids::kNameBox)) b3->rect.x = 0.11f;
    CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(
        &project, v2, v3, "界面：调整「姓名框」", "ui:prop:dialogue.name:7")));
    CHECK(bus.history_size() == 2);

    // 空 key（重置类动作）永不合并
    gal::ui::UiLayout v4 = v3;
    if (gal::ui::UiElement* b4 = v4.find(gal::ui::ui_ids::kNameBox)) b4->rect.x = 0.12f;
    CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(
        &project, v3, v4, "界面：重置「姓名框」", std::string{})));
    CHECK(bus.history_size() == 3);

    // 终态校验：最后一条命令执行后布局应为 v4
    CHECK(project.ui.to_json() == v4.to_json());
    CHECK(bus.undo());
    CHECK(project.ui.to_json() == v3.to_json());

    // 合并路径也要清 redo：否则重做会用旧快照覆盖合并后的终态
    {
        gal::ui::UiLayout x1 = project.ui;
        if (gal::ui::UiElement* b = x1.find(gal::ui::ui_ids::kDialogueBox)) b->rect.x = 0.07f;
        gal::ui::UiLayout x2 = x1;
        if (gal::ui::UiElement* b = x2.find(gal::ui::ui_ids::kDialogueBox)) b->rect.x = 0.08f;
        gal::ui::UiLayout x3 = x2;
        if (gal::ui::UiElement* b = x3.find(gal::ui::ui_ids::kDialogueBox)) b->rect.x = 0.09f;

        CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(&project, x1, x2, "合并", "k1")));
        CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(&project, x2, x3, "另一条", "k2")));
        CHECK(bus.undo()); // k2 进 redo
        CHECK(bus.can_redo());
        // 同 key 合入栈顶（k1）后，redo 里的 k2 已经与当前状态不连续，必须被清掉
        CHECK(bus.dispatch(std::make_unique<EditUiLayoutCommand>(&project, x1, x3, "合并", "k1")));
        CHECK(!bus.can_redo());
    }
}

// 界面编辑事务：一次交互一条历史、空操作不入历史、进行中重复 begin 不换起点。
// 这三条是面板"拖动/属性/重置"三种入口共同依赖的语义，必须在不启动 GUI 的情况下可验证。
void test_ui_edit_session() {
    using gal::editor::core::CommandBus;
    using gal::editor::core::UiEditSession;

    gal::ir::Project project = gal::ir::make_sample_project();
    CommandBus bus;
    UiEditSession session;

    const std::string original = project.ui.to_json();

    // 1) 开了事务但没改：不产生历史
    session.begin(UiEditSession::Kind::Move, "dialogue.box", "对话框", "ui:move:dialogue.box",
                  project.ui);
    CHECK(session.active());
    CHECK(!session.commit(&project, bus));
    CHECK(!session.active());
    CHECK(bus.history_size() == 0);

    // 2) 改动后提交：1 条历史，撤销回到开始前
    session.begin(UiEditSession::Kind::Move, "dialogue.box", "对话框", "ui:move:dialogue.box",
                  project.ui);
    if (gal::ui::UiElement* box = project.ui.find(gal::ui::ui_ids::kDialogueBox)) {
        box->rect.y = 0.55f;
    }
    CHECK(session.commit(&project, bus));
    CHECK(bus.history_size() == 1);
    // commit 成功后事务必须清空：否则下一次 begin 会被守卫吞掉，面板再也开不了新事务。
    CHECK(!session.active());
    CHECK(!session.commit(&project, bus)); // 空事务再提交不应产生第二条
    CHECK(bus.history_size() == 1);
    CHECK(bus.undo_label() == "界面：移动「对话框」");
    CHECK(bus.undo());
    CHECK(project.ui.to_json() == original);

    // 3) 事务进行中重复 begin：起点仍是第一次，撤销能回到最初
    CHECK(bus.redo()); // 回到 y=0.55
    session.begin(UiEditSession::Kind::Resize, "dialogue.box", "对话框", "ui:resize:dialogue.box",
                  project.ui);
    if (gal::ui::UiElement* box = project.ui.find(gal::ui::ui_ids::kDialogueBox)) {
        box->rect.h = 0.30f;
    }
    // 模拟拖动途中再次调用 begin（面板每帧都会调）
    session.begin(UiEditSession::Kind::Resize, "dialogue.box", "对话框", "ui:resize:dialogue.box",
                  project.ui);
    if (gal::ui::UiElement* box = project.ui.find(gal::ui::ui_ids::kDialogueBox)) {
        box->rect.h = 0.32f;
    }
    CHECK(session.commit(&project, bus));
    CHECK(bus.undo());
    // 撤销应回到"这次缩放之前"（y=0.55、h=0.345），而不是中途的 0.30
    const gal::ui::UiElement& box = project.ui.element_or_default(gal::ui::ui_ids::kDialogueBox);
    CHECK(std::fabs(box.rect.h - 0.345f) <= 1e-3f);

    // 4) 两次独立属性事务（key 带递增序号）不会被合并
    const std::size_t before_count = bus.history_size();
    session.begin(UiEditSession::Kind::Property, "dialogue.name", "姓名框", "ui:prop:name:1",
                  project.ui);
    if (gal::ui::UiElement* el = project.ui.find(gal::ui::ui_ids::kNameBox)) el->rect.x = 0.09f;
    CHECK(session.commit(&project, bus));
    session.begin(UiEditSession::Kind::Property, "dialogue.name", "姓名框", "ui:prop:name:2",
                  project.ui);
    if (gal::ui::UiElement* el = project.ui.find(gal::ui::ui_ids::kNameBox)) el->rect.x = 0.10f;
    CHECK(session.commit(&project, bus));
    CHECK(bus.history_size() == before_count + 2);

    // 4.5) 空指针路径：不应崩溃，也不应产生历史
    UiEditSession orphan;
    orphan.begin(UiEditSession::Kind::Property, "x", "X", "ui:prop:x", project.ui);
    CHECK(!orphan.commit(nullptr, bus));
    CHECK(!orphan.active());
    CHECK(!gal::editor::core::dispatch_layout_change(nullptr, bus, project.ui, "空工程"));

    // 5) 一次性操作：无变化不登记，有变化可撤销
    const gal::ui::UiLayout snapshot = project.ui;
    CHECK(!gal::editor::core::dispatch_layout_change(&project, bus, snapshot, "界面：重置"));
    if (gal::ui::UiElement* el = project.ui.find(gal::ui::ui_ids::kNameBox)) el->rect.x = 0.15f;
    CHECK(gal::editor::core::dispatch_layout_change(&project, bus, snapshot, "界面：重置"));
    CHECK(bus.undo());
    CHECK(project.ui.to_json() == snapshot.to_json());
}

void test_ui_screens() {
    using namespace gal::ui;
    auto close = [](float a, float b) { return std::fabs(a - b) <= 1e-3f; };

    // 动作 / 类型名表：字符串是持久化格式，必须往返一致。
    const UiAction actions[] = {UiAction::None, UiAction::NewGame, UiAction::Continue,
                                UiAction::Settings, UiAction::Quit, UiAction::Resume,
                                UiAction::Save, UiAction::Load, UiAction::Delete,
                                UiAction::BackToTitle, UiAction::Close, UiAction::SortBySlot,
                                UiAction::SortByRecent, UiAction::BgmVolume,
                                UiAction::SfxVolume, UiAction::VoiceVolume,
                                UiAction::TextSpeed, UiAction::AutoDelay, UiAction::SkipUnread,
                                UiAction::ResetSettings, UiAction::Backlog, UiAction::AutoLoad,
                                UiAction::ToggleAuto, UiAction::ToggleSkip, UiAction::Hide};
    for (const UiAction action : actions) {
        CHECK(ui_action_from_name(ui_action_name(action)) == action);
    }
    CHECK(ui_action_name(UiAction::None)[0] == '\0');
    CHECK(ui_action_from_name("auto_load") == UiAction::AutoLoad);
    CHECK(ui_action_from_name("future_action") == UiAction::None);
    CHECK(item_kind_from_name(item_kind_name(UiItemKind::Slider), nullptr) == false);
    UiItemKind kind = UiItemKind::Button;
    CHECK(item_kind_from_name("toggle", &kind) && kind == UiItemKind::Toggle);

    // 五个屏幕与五个窗口元素：默认值可查、panel 指向真实窗口元素。
    const UiLayout& layout = default_layout_ref();
    CHECK(&layout == &default_layout_ref());
    CHECK(layout.elements.size() == 12);
    CHECK(layout.screens.size() == 5);
    const char* ids[] = {screen_ids::kTitle, screen_ids::kPause, screen_ids::kSave,
                         screen_ids::kSettings, screen_ids::kBacklog};
    for (int i = 0; i < 5; ++i) {
        const UiScreen* screen = layout.find_screen(ids[i]);
        CHECK(screen != nullptr);
        if (screen == nullptr) continue;
        CHECK(screen->id == ids[i]);
        CHECK(!screen->panel_id.empty());
        CHECK(is_window_element(screen->panel_id));
        CHECK(layout.find(screen->panel_id) != nullptr);
        CHECK(!screen->items.empty());
    }
    const UiScreen& save = layout.screen_or_default(screen_ids::kSave);
    // SP 套装：每页 5 列 × 2 行 = 10 个槽位（对照参考存档页）。
        CHECK(save.columns == 5);
    CHECK(save.items.size() == 7);
    const UiScreenItem* auto_item = nullptr;
    for (const UiScreenItem& item : save.items) {
        if (item.action == "auto_load") auto_item = &item;
    }
    CHECK(auto_item != nullptr);
    CHECK(auto_item != nullptr && auto_item->hint == "auto");
    CHECK(ui_action_from_name(auto_item != nullptr ? auto_item->action : "") ==
          UiAction::AutoLoad);

    // 窗口几何：720p 像素尺寸在 1280x720 下居中，视觉矩形与选框一致。
    const UiElement& save_element = layout.element_or_default(ui_ids::kSaveWindow);
    CHECK(close(save_element.window_w_px, 760.0f));
    CHECK(close(save_element.window_h_px, 716.0f));
    const PixelRect rect = resolve_window_rect(save_element, 1280.0f, 720.0f);
    CHECK(close(rect.x, 260.0f) && close(rect.y, 2.0f));
    CHECK(close(rect.w, 760.0f) && close(rect.h, 716.0f));
    const PixelRect visual = element_visual_rect(save_element, 1280.0f, 720.0f, 0);
    CHECK(close(visual.x, rect.x) && close(visual.w, rect.w));
    CHECK(auto_font_size(ui_ids::kSaveWindow, 720.0f) <= 20.0f);
    CHECK(auto_font_size(ui_ids::kTitleMenu, 720.0f) <= 22.0f);

    // 老工程升级：补齐元素与屏幕，已有屏幕不被覆盖。
    UiLayout upgraded;
    for (int i = 0; i < 6; ++i) upgraded.elements.push_back(layout.elements[i]);
    upgraded.screens.push_back(layout.screen_or_default(screen_ids::kTitle));
    upgraded.screens[0].title = "作者改过的标题";
    upgraded.ensure_defaults();
    CHECK(upgraded.elements.size() == 12);
    CHECK(upgraded.screens.size() == 5);
    CHECK(upgraded.screens[0].title == "作者改过的标题");
    upgraded.reset_screen(screen_ids::kTitle);
    CHECK(upgraded.screens[0].title == layout.screen_or_default(screen_ids::kTitle).title);

    // JSON 往返：屏幕条目、窗口像素尺寸都不丢。
    std::string error;
    UiLayout round;
    CHECK(round.from_json(layout.to_json(), &error));
    CHECK(error.empty());
    CHECK(round.screens.size() == 5);
    CHECK(round.elements.size() == 12);
    CHECK(round.element_or_default(ui_ids::kSaveWindow).window_w_px ==
          save_element.window_w_px);
    CHECK(round.screen_or_default(screen_ids::kTitle).items.size() ==
          layout.screen_or_default(screen_ids::kTitle).items.size());
    UiLayout legacy;
    CHECK(legacy.from_json("{\"elements\":[{\"id\":\"dialogue.box\"}]}", &error));
    CHECK(legacy.screens.empty());
    legacy.ensure_defaults();
    CHECK(legacy.screens.size() == 5);

    // clamp：未知 action 原样保留（未来版本/作者扩展），坏区间只修那一项。
    UiLayout custom = layout;
    custom.screens[0].items[0].action = "future_action";
    custom.screens[0].columns = 99;
    custom.screens[1].items[0].min_value = 10.0f;
    custom.screens[1].items[0].max_value = 1.0f;
    custom.clamp();
    CHECK(custom.screens[0].items[0].action == "future_action");
    CHECK(custom.screens[0].columns == 8);
    CHECK(custom.screens[1].items[0].max_value > custom.screens[1].items[0].min_value);
    CHECK(custom.screens[1].items[1].label == layout.screens[1].items[1].label);

    CHECK(layout.validate().empty());
    UiLayout duplicate = layout;
    duplicate.screens.push_back(layout.screens[0]);
    CHECK(!duplicate.validate().empty());
}


// 已读标记文件新增了 visited（记录页数据）。这里钉住三件事：
// 键格式稳定、落盘/回读不丢、缺字段的老文件不报错也不影响已读标记。
void test_read_marks_progress() {
    using gal::game::ReadMarkStore;
    // 键带长度前缀：空段与含 "/" 的 id 都不会撞键。
    CHECK(ReadMarkStore::progress_key("s1", "n2") == "2:s1/2:n2");
    CHECK(ReadMarkStore::progress_key("", "n2") == "0:/2:n2");
    CHECK(ReadMarkStore::progress_key("s1", "") == "2:s1/0:");
    CHECK(ReadMarkStore::progress_key("a/b", "") != ReadMarkStore::progress_key("a", "b"));

    const std::string path = "test_read_marks_progress.json";
    std::remove(path.c_str());

    ReadMarkStore store;
    store.mark_session(ReadMarkStore::hash_of("甲", "第一句"));
    store.commit_session();
    store.mark_progress(ReadMarkStore::progress_key("s1", "n2"));
    CHECK(store.progress_seen(ReadMarkStore::progress_key("s1", "n2")));
    CHECK(!store.progress_seen(ReadMarkStore::progress_key("s1", "n3")));
    CHECK(store.persist(path));

    ReadMarkStore loaded;
    loaded.load(path);
    CHECK(loaded.progress_seen(ReadMarkStore::progress_key("s1", "n2")));
    CHECK(loaded.persisted_count() == 1); // 新字段不能让已读标记丢失

    // 老文件（只有 marks，没有 visited）：按空集处理，已读标记照常读出来。
    const std::string legacy = "test_read_marks_legacy.json";
    {
        std::FILE* f = std::fopen(legacy.c_str(), "wb");
        CHECK(f != nullptr);
        if (f != nullptr) {
            const char* text = "{\"version\":1,\"marks\":[123]}";
            std::fwrite(text, 1, std::string(text).size(), f);
            std::fclose(f);
        }
    }
    ReadMarkStore old_store;
    old_store.load(legacy);
    CHECK(old_store.persisted_count() == 1);
    CHECK(old_store.visited_progress().empty());

    // v1 的裸键 "scene/node" 要迁移成新格式，否则升级后记录页全部变回未到达。
    const std::string migrated = "test_read_marks_migrate.json";
    {
        std::FILE* f = std::fopen(migrated.c_str(), "wb");
        CHECK(f != nullptr);
        if (f != nullptr) {
            const char* text = "{\"version\":1,\"marks\":[],\"visited\":[\"s1/n2\"]}";
            std::fwrite(text, 1, std::string(text).size(), f);
            std::fclose(f);
        }
    }
    ReadMarkStore v1;
    v1.load(migrated);
    CHECK(v1.progress_seen(ReadMarkStore::progress_key("s1", "n2")));
    CHECK(!v1.progress_seen("s1/n2"));
    std::remove(migrated.c_str());

    std::remove(path.c_str());
    std::remove(legacy.c_str());
}

// ---------------------------------------------------------------------------
// 九宫格切片几何：运行时与设计器共用的纯函数 nine_slice_rects 的契约断言。
// ---------------------------------------------------------------------------
void test_nine_slice() {
    namespace ui = gal::ui;
    auto near = [](float a, float b) { return std::fabs(a - b) <= 1e-3f; };

    // ---- 1. slice 全 0 -> 退化为整图拉伸：四角/四边退化，中心格覆盖整个底板与整张贴图 ----
    {
        const ui::PixelRect box{10.0f, 20.0f, 300.0f, 150.0f};
        ui::NineSliceCell cells[ui::kNineSliceCells];
        ui::nine_slice_rects(box, 600.0f, 300.0f, 0.0f, 0.0f, 0.0f, 0.0f, 720.0f, nullptr, cells);
        for (int i = 0; i < ui::kNineSliceCells; ++i) {
            if (i == 4) continue; // 中心格
            CHECK(cells[i].dest.w <= 0.0f || cells[i].dest.h <= 0.0f);
        }
        const ui::NineSliceCell& c = cells[4];
        CHECK(near(c.dest.x, 10.0f) && near(c.dest.y, 20.0f));
        CHECK(near(c.dest.w, 300.0f) && near(c.dest.h, 150.0f));
        CHECK(near(c.src.x, 0.0f) && near(c.src.y, 0.0f));
        CHECK(near(c.src.w, 600.0f) && near(c.src.h, 300.0f));
    }

    // ---- 2. 四边切片：9 格不重叠、恰好铺满底板；四角保持"切片尺寸"不拉伸 ----
    {
        const ui::PixelRect box{0.0f, 0.0f, 400.0f, 200.0f};
        // stage_h=720 时 scale_px 为 1:1，dest 切片 = 传入的 720p 基准值。
        const float sl = 40.0f, sr = 50.0f, st = 30.0f, sb = 20.0f;
        ui::NineSlice slc{};
        ui::NineSliceCell cells[ui::kNineSliceCells];
        ui::nine_slice_rects(box, 800.0f, 400.0f, sl, sr, st, sb, 720.0f, &slc, cells);
        // 贴图 800x400 是底板 400x200 的 2 倍：源切片 = dest 切片 × 2。
        CHECK(near(slc.dest_l, sl) && near(slc.dest_r, sr));
        CHECK(near(slc.dest_t, st) && near(slc.dest_b, sb));
        CHECK(near(slc.src_l, sl * 2.0f) && near(slc.src_r, sr * 2.0f));
        CHECK(near(slc.src_t, st * 2.0f) && near(slc.src_b, sb * 2.0f));

        // 每行三列宽度之和 = box.w、x 首尾相接不重叠；每列三行同理。
        for (int row = 0; row < 3; ++row) {
            const float w0 = cells[row * 3 + 0].dest.w;
            const float w1 = cells[row * 3 + 1].dest.w;
            const float w2 = cells[row * 3 + 2].dest.w;
            CHECK(near(w0 + w1 + w2, box.w));
            CHECK(near(cells[row * 3 + 0].dest.x, box.x));
            CHECK(near(cells[row * 3 + 1].dest.x, box.x + w0));
            CHECK(near(cells[row * 3 + 2].dest.x, box.x + w0 + w1));
        }
        for (int col = 0; col < 3; ++col) {
            const float h0 = cells[0 * 3 + col].dest.h;
            const float h1 = cells[1 * 3 + col].dest.h;
            const float h2 = cells[2 * 3 + col].dest.h;
            CHECK(near(h0 + h1 + h2, box.h));
            CHECK(near(cells[0 * 3 + col].dest.y, box.y));
            CHECK(near(cells[1 * 3 + col].dest.y, box.y + h0));
            CHECK(near(cells[2 * 3 + col].dest.y, box.y + h0 + h1));
        }
        // 四角原样：目标尺寸 = 切片，源尺寸 = 切片 × 2（不被拉伸）。
        CHECK(near(cells[0].dest.w, sl) && near(cells[0].dest.h, st));
        CHECK(near(cells[0].src.w, sl * 2.0f) && near(cells[0].src.h, st * 2.0f));
        CHECK(near(cells[2].dest.w, sr) && near(cells[8].dest.h, sb));
    }

    // ---- 3. 非法值收敛：负切片按 0 处理；超过半边的切片夹到半边（矩形不反转）----
    {
        const ui::PixelRect box{0.0f, 0.0f, 200.0f, 100.0f};
        ui::NineSlice slc{};
        ui::NineSliceCell cells[ui::kNineSliceCells];
        ui::nine_slice_rects(box, 200.0f, 100.0f, -30.0f, 500.0f, -10.0f, 500.0f, 720.0f, &slc,
                             cells);
        CHECK(near(slc.dest_l, 0.0f));   // 负值归 0
        CHECK(near(slc.dest_t, 0.0f));
        CHECK(near(slc.dest_r, 100.0f)); // 500 -> 夹到半宽 100
        CHECK(near(slc.dest_b, 50.0f));  // 500 -> 夹到半高 50
        CHECK(cells[4].dest.w >= -1e-3f && cells[4].dest.h >= -1e-3f); // 中心不反转
    }

    // ---- 4. 默认布局零回归：新字段默认全 0 / 空，老工程观感不变 ----
    {
        const ui::UiLayout layout = ui::UiLayout::default_layout();
        for (const auto& e : layout.elements) {
            CHECK(e.style.image.empty());
            CHECK(near(e.style.slice_l, 0.0f) && near(e.style.slice_r, 0.0f));
            CHECK(near(e.style.slice_t, 0.0f) && near(e.style.slice_b, 0.0f));
            CHECK(near(e.style.image_alpha, 1.0f));
            CHECK(near(e.style.text_outline_px, 0.0f));
            CHECK(near(e.style.text_shadow_px, 0.0f));
            CHECK(e.style.text_shadow_rgba == 0x00000000u);
        }
    }

    // ---- 5. JSON 往返 + 向后兼容：老 JSON（无新字段）读回取默认值 ----
    {
        ui::UiLayout layout = ui::UiLayout::default_layout();
        layout.find(ui::ui_ids::kDialogueBox)->style.image = "ui/frame";
        layout.find(ui::ui_ids::kDialogueBox)->style.slice_l = 24.0f;
        layout.find(ui::ui_ids::kDialogueBox)->style.text_outline_px = 2.0f;
        layout.find(ui::ui_ids::kDialogueBox)->style.text_shadow_px = 3.0f;
        layout.find(ui::ui_ids::kDialogueBox)->style.text_shadow_rgba = 0x00000096u;
        ui::UiLayout round;
        std::string err;
        CHECK(round.from_json(layout.to_json(), &err));
        const ui::UiElement* rb = round.find(ui::ui_ids::kDialogueBox);
        CHECK(rb->style.image == "ui/frame");
        CHECK(near(rb->style.slice_l, 24.0f));
        CHECK(near(rb->style.text_outline_px, 2.0f));
        CHECK(near(rb->style.text_shadow_px, 3.0f));
        CHECK(rb->style.text_shadow_rgba == 0x00000096u);

        // 老工程 JSON：style 里没有任何新字段 -> 读回默认（image 空、slice/outline/shadow 0）。
        const char* legacy =
            R"({"version":1,"name":"old","elements":[{"id":"dialogue.box",)"
            R"("rect":{"x":0.02,"y":0.65,"w":0.96,"h":0.34},"style":{"fill_alpha":0.5}}]})";
        ui::UiLayout old_layout;
        CHECK(old_layout.from_json(legacy, &err));
        const ui::UiElement* ob = old_layout.find(ui::ui_ids::kDialogueBox);
        CHECK(ob != nullptr);
        CHECK(ob->style.image.empty());
        CHECK(near(ob->style.slice_l, 0.0f));
        CHECK(near(ob->style.text_outline_px, 0.0f));
        CHECK(near(ob->style.text_shadow_px, 0.0f));
    }

    // ---- 6. validate 软提示：设了贴图但四边切片全 0（非阻断）----
    {
        ui::UiLayout layout = ui::UiLayout::default_layout();
        layout.find(ui::ui_ids::kDialogueBox)->style.image = "ui/frame";
        bool hinted = false;
        for (const auto& s : layout.validate()) {
            if (s.find("切片") != std::string::npos) hinted = true;
        }
        CHECK(hinted);
    }
}

// 角色设定系统：Character 进工程 + 序列化向后兼容 + 纯查询 + 命令可撤销。
void test_characters() {
    using namespace gal;
    namespace ecore = gal::editor::core;

    // 1) 示例工程含 sakura / protagonist（从 demo 硬编码迁移而来）。
    ir::Project project = ir::make_sample_project();
    CHECK(project.characters.size() == 2);
    const ir::Character* sakura = ir::find_character_by_name(project, "樱");
    CHECK(sakura != nullptr && sakura->id == "sakura");
    CHECK(sakura != nullptr && !sakura->color.empty());
    CHECK(ir::find_character_by_name(project, "主人公") != nullptr);
    // speaker 存的是显示名：示例对白里 speaker 与角色 name 必须对得上。
    CHECK(ir::count_speaker_references(project, "主人公") > 0);
    CHECK(ir::count_speaker_references(project, "樱") > 0);

    // 2) 序列化往返无损：characters 字段进 JSON 又完整读回。
    const std::string json = ir::project_to_json(project);
    CHECK(json.find("characters") != std::string::npos);
    CHECK(json.find("sakura") != std::string::npos);
    ir::Project restored;
    std::string error;
    CHECK(ir::project_from_json(json, &restored, &error));
    CHECK(error.empty());
    CHECK(restored.characters.size() == project.characters.size());
    CHECK(restored.characters[0].id == project.characters[0].id);
    CHECK(restored.characters[0].name == project.characters[0].name);
    CHECK(restored.characters[0].color == project.characters[0].color);
    CHECK(restored.characters[0].sprite == project.characters[0].sprite);
    CHECK(restored.characters[0].description == project.characters[0].description);

    // 3) 向后兼容：老工程没有 characters 字段 -> 读回空 vector，不报错。
    const char* legacy =
        "{\"format\":\"galgame-ir\",\"version\":\"1.0\",\"name\":\"老工程\","
        "\"entry_scene\":\"main\",\"scenes\":[]}";
    ir::Project legacy_project;
    CHECK(ir::project_from_json(legacy, &legacy_project, &error));
    CHECK(error.empty());
    CHECK(legacy_project.characters.empty());

    // 4) 空角色表写出时不产生 characters 键（减少 diff 噪音）。
    ir::Project empty_chars;
    empty_chars.name = "空角色";
    const std::string empty_json = ir::project_to_json(empty_chars);
    CHECK(empty_json.find("characters") == std::string::npos);

    // 5) 纯查询：speaker_options 去重、跳过空名、保序；find 对空串/未知名返回空。
    ir::Project opts;
    opts.characters = {
        {"a", "阿尔", "", "", ""},
        {"b", "贝塔", "", "", ""},
        {"c", "", "", "", ""},     // 空名应被跳过
        {"d", "阿尔", "", "", ""}, // 同名应去重
    };
    const std::vector<std::string> options = ir::speaker_options(opts);
    CHECK(options.size() == 2);
    CHECK(options[0] == "阿尔");
    CHECK(options[1] == "贝塔");
    CHECK(ir::find_character_by_name(opts, "不存在") == nullptr);
    CHECK(ir::find_character_by_name(opts, "") == nullptr);

    // 6) count_speaker_references：统计工程内引用某显示名的对白条数（只数 Say）。
    ir::Scene scene;
    scene.id = "main";
    ir::Node n;
    n.id = "n1";
    ir::Action s1; s1.type = ir::ActionType::Say; s1.speaker = "阿尔";
    ir::Action s2; s2.type = ir::ActionType::Say; s2.speaker = "阿尔";
    ir::Action s3; s3.type = ir::ActionType::Say; s3.speaker = "贝塔";
    ir::Action bg; bg.type = ir::ActionType::Background; bg.resource_id = "bg"; // 非 Say 不算
    n.actions = {s1, s2, s3, bg};
    scene.nodes.push_back(n);
    opts.scenes.push_back(scene);
    CHECK(ir::count_speaker_references(opts, "阿尔") == 2);
    CHECK(ir::count_speaker_references(opts, "贝塔") == 1);
    CHECK(ir::count_speaker_references(opts, "没人") == 0);
    CHECK(ir::count_speaker_references(opts, "") == 0);

    // 7) 角色命令：增 / 删 / 改字段全部可撤销可重做。
    ir::Project work;
    work.characters = {{"existing", "既有", "#ffffff", "", ""}};
    ecore::CommandBus bus;

    CHECK(bus.dispatch(std::make_unique<ecore::SetCharacterFieldCommand>(
        &work, 0, ecore::CharacterField::Name, "改名")));
    CHECK(work.characters[0].name == "改名");
    CHECK(bus.undo());
    CHECK(work.characters[0].name == "既有");
    CHECK(bus.redo());
    CHECK(work.characters[0].name == "改名");

    ir::Character added;
    added.id = "new";
    added.name = "新人";
    CHECK(bus.dispatch(std::make_unique<ecore::AddCharacterCommand>(&work, added)));
    CHECK(work.characters.size() == 2);
    CHECK(bus.undo());
    CHECK(work.characters.size() == 1);
    CHECK(bus.redo());
    CHECK(work.characters.size() == 2);
    CHECK(work.characters[1].id == "new");

    CHECK(ecore::RemoveCharacterCommand::count_references_at(work, 1) == 0); // "新人"无引用
    CHECK(bus.dispatch(std::make_unique<ecore::RemoveCharacterCommand>(&work, 1)));
    CHECK(work.characters.size() == 1);
    CHECK(bus.undo());
    CHECK(work.characters.size() == 2);
    CHECK(work.characters[1].id == "new");

    // 越界命令安全失败，不崩、不进历史。
    CHECK(!bus.dispatch(std::make_unique<ecore::SetCharacterFieldCommand>(
        &work, 99, ecore::CharacterField::Name, "x")));
}

int main() {
    test_json();
    test_theme();
    test_command_bus();
    test_set_field_command();
    test_dialogue_commands();
    test_selection();
    test_panel_registry();
    test_expression();
    test_inspector_model();
    test_meta_registry_ordering();
    test_ir_document();
    test_editor_ops();
    test_game_settings();
    test_read_marks_progress();
    test_action_commands();
    test_characters();
    test_node_link_edit();
    test_ui_presets();
    test_ui_layout();
    test_ui_screens();
    test_ui_layout_command();
    test_ui_edit_session();
    test_nine_slice();

    std::printf("%d 项断言，%d 项失败\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
