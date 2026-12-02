#include "gal/ir/ir_document.h"

#include "gal/core/json.h"
#include "gal/util/action_meta.h"
#include "gal/ir/migration.h"
#include "gal/util/path_util.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace gal::ir {
namespace {

using gal::core::Json;

Json action_to_json(const Action& a) {
    Json j = Json::object();
    j.set("type", Json::string(action_type_name(a.type)));

    if (!a.speaker.empty()) j.set("speaker", Json::string(a.speaker));
    if (!a.text.empty()) j.set("text", Json::string(a.text));
    if (!a.voice.empty()) j.set("voice", Json::string(a.voice));

    if (!a.choices.empty()) {
        Json arr = Json::array();
        for (const auto& c : a.choices) {
            Json item = Json::object();
            item.set("text", Json::string(c.text));
            item.set("target_node", Json::string(c.target_node));
            arr.push(std::move(item));
        }
        j.set("choices", std::move(arr));
    }

    if (!a.target_node.empty()) j.set("target_node", Json::string(a.target_node));
    if (!a.expression.empty()) j.set("expression", Json::string(a.expression));
    if (!a.true_node.empty()) j.set("true_node", Json::string(a.true_node));
    if (!a.false_node.empty()) j.set("false_node", Json::string(a.false_node));
    if (!a.variable_name.empty()) j.set("variable_name", Json::string(a.variable_name));
    if (!a.variable_value.empty()) j.set("variable_value", Json::string(a.variable_value));
    if (!a.resource_id.empty()) j.set("resource_id", Json::string(a.resource_id));
    if (!a.slot.empty()) j.set("slot", Json::string(a.slot));
    if (!a.audio_channel.empty()) j.set("audio_channel", Json::string(a.audio_channel));
    if (!a.audio_op.empty()) j.set("audio_op", Json::string(a.audio_op));
    if (a.duration_ms > 0.0) j.set("duration_ms", Json::from_number(a.duration_ms));
    if (a.fade_ms > 0.0) j.set("fade_ms", Json::from_number(a.fade_ms));
    return j;
}

bool json_to_action(const Json& j, Action* out, std::string* error) {
    if (j.type != Json::Type::Object) {
        if (error) *error = "action 必须是对象";
        return false;
    }
    const Json* type = j.find("type");
    if (type == nullptr || type->type != Json::Type::String) {
        if (error) *error = "action 缺少 type 字符串";
        return false;
    }
    out->type = action_type_from_name(type->as_string());
    out->speaker = j.find("speaker") ? j.find("speaker")->as_string() : "";
    out->text = j.find("text") ? j.find("text")->as_string() : "";
    out->voice = j.find("voice") ? j.find("voice")->as_string() : "";
    out->target_node = j.find("target_node") ? j.find("target_node")->as_string() : "";
    out->expression = j.find("expression") ? j.find("expression")->as_string() : "";
    out->true_node = j.find("true_node") ? j.find("true_node")->as_string() : "";
    out->false_node = j.find("false_node") ? j.find("false_node")->as_string() : "";
    out->variable_name = j.find("variable_name") ? j.find("variable_name")->as_string() : "";
    out->variable_value = j.find("variable_value") ? j.find("variable_value")->as_string() : "";
    out->resource_id = j.find("resource_id") ? j.find("resource_id")->as_string() : "";
    out->slot = j.find("slot") ? j.find("slot")->as_string() : "";
    out->audio_channel = j.find("audio_channel") ? j.find("audio_channel")->as_string() : "";
    out->audio_op = j.find("audio_op") ? j.find("audio_op")->as_string() : "";
    out->duration_ms = j.find("duration_ms") ? j.find("duration_ms")->as_number() : 0.0;
    out->fade_ms = j.find("fade_ms") ? j.find("fade_ms")->as_number() : 0.0;

    if (const Json* choices = j.find("choices")) {
        if (choices->type == Json::Type::Array) {
            for (const auto& item : choices->items) {
                Choice c;
                c.text = item.find("text") ? item.find("text")->as_string() : "";
                c.target_node = item.find("target_node") ? item.find("target_node")->as_string() : "";
                out->choices.push_back(std::move(c));
            }
        }
    }
    return true;
}

Json node_to_json(const Node& n) {
    Json j = Json::object();
    j.set("id", Json::string(n.id));
    j.set("title", Json::string(n.title));
    j.set("editor_x", Json::from_number(n.editor_x));
    j.set("editor_y", Json::from_number(n.editor_y));
    if (!n.parent_id.empty()) {
        j.set("parent_id", Json::string(n.parent_id));
    }
    Json arr = Json::array();
    for (const auto& a : n.actions) arr.push(action_to_json(a));
    j.set("actions", std::move(arr));
    return j;
}

bool json_to_node(const Json& j, Node* out, std::string* error) {
    if (j.type != Json::Type::Object) {
        if (error) *error = "node 必须是对象";
        return false;
    }
    out->id = j.find("id") ? j.find("id")->as_string() : "";
    out->title = j.find("title") ? j.find("title")->as_string() : "";
    out->editor_x = j.find("editor_x") ? static_cast<float>(j.find("editor_x")->as_number()) : 0.0f;
    out->editor_y = j.find("editor_y") ? static_cast<float>(j.find("editor_y")->as_number()) : 0.0f;
    out->parent_id = j.find("parent_id") ? j.find("parent_id")->as_string() : "";
    if (const Json* actions = j.find("actions")) {
        if (actions->type != Json::Type::Array) {
            if (error) *error = "node.actions 必须是数组";
            return false;
        }
        for (const auto& item : actions->items) {
            Action a;
            if (!json_to_action(item, &a, error)) return false;
            out->actions.push_back(std::move(a));
        }
    }
    return true;
}

} // namespace

// 类型名与反查统一走 action_meta 单一表，消除与编辑器面板的重复维护。
const char* action_type_name(ActionType type) {
    return action_meta(type).name;
}

ActionType action_type_from_name(const std::string& name) {
    for (const ActionMetaEntry& entry : kActionMeta) {
        if (name == entry.name) return entry.type;
    }
    return ActionType::Say;
}

const Node* Scene::find_node(const std::string& node_id) const {
    for (const auto& n : nodes) if (n.id == node_id) return &n;
    return nullptr;
}

Node* Scene::find_node(const std::string& node_id) {
    for (auto& n : nodes) if (n.id == node_id) return &n;
    return nullptr;
}

const Scene* Project::find_scene(const std::string& scene_id) const {
    for (const auto& s : scenes) if (s.id == scene_id) return &s;
    return nullptr;
}

Scene* Project::find_scene(const std::string& scene_id) {
    for (auto& s : scenes) if (s.id == scene_id) return &s;
    return nullptr;
}

const Character* find_character_by_name(const Project& project, const std::string& speaker_name) {
    if (speaker_name.empty()) return nullptr;
    for (const Character& c : project.characters) {
        if (c.name == speaker_name) return &c;
    }
    return nullptr;
}

std::vector<std::string> speaker_options(const Project& project) {
    std::vector<std::string> options;
    for (const Character& c : project.characters) {
        if (c.name.empty()) continue;
        // speaker 按 name 匹配，同名角色在下拉里只会重复，因此去重保序。
        bool dup = false;
        for (const std::string& existing : options) {
            if (existing == c.name) { dup = true; break; }
        }
        if (!dup) options.push_back(c.name);
    }
    return options;
}

int count_speaker_references(const Project& project, const std::string& speaker_name) {
    if (speaker_name.empty()) return 0;
    int count = 0;
    for (const Scene& scene : project.scenes) {
        for (const Node& node : scene.nodes) {
            for (const Action& action : node.actions) {
                if (action.type == ActionType::Say && action.speaker == speaker_name) ++count;
            }
        }
    }
    return count;
}

std::string project_to_json(const Project& project) {
    Json root = Json::object();
    root.set("format", Json::string("galgame-ir"));
    root.set("version", Json::string(project.version));
    root.set("name", Json::string(project.name));
    root.set("entry_scene", Json::string(project.entry_scene));

    Json vars = Json::object();
    for (const auto& kv : project.initial_variables) vars.set(kv.first, Json::string(kv.second));
    root.set("initial_variables", std::move(vars));

    Json resources = Json::array();
    for (const auto& r : project.resources) {
        Json item = Json::object();
        item.set("id", Json::string(r.id));
        item.set("path", Json::string(r.path));
        item.set("type", Json::string(r.type));
        resources.push(std::move(item));
    }
    root.set("resources", std::move(resources));

    // 角色设定表。空表不写键，避免老工程 diff 出一堆空数组噪音。
    if (!project.characters.empty()) {
        Json characters = Json::array();
        for (const auto& c : project.characters) {
            Json item = Json::object();
            item.set("id", Json::string(c.id));
            item.set("name", Json::string(c.name));
            // color/sprite/description 可空，空值不写，保持工程文件精简可读。
            if (!c.color.empty()) item.set("color", Json::string(c.color));
            if (!c.sprite.empty()) item.set("sprite", Json::string(c.sprite));
            if (!c.description.empty()) item.set("description", Json::string(c.description));
            characters.push(std::move(item));
        }
        root.set("characters", std::move(characters));
    }

    Json scenes = Json::array();
    for (const auto& s : project.scenes) {
        Json sj = Json::object();
        sj.set("id", Json::string(s.id));
        sj.set("title", Json::string(s.title));
        sj.set("entry_node", Json::string(s.entry_node));
        Json nodes = Json::array();
        for (const auto& n : s.nodes) nodes.push(node_to_json(n));
        sj.set("nodes", std::move(nodes));
        scenes.push(std::move(sj));
    }
    root.set("scenes", std::move(scenes));

    // ui 以嵌套对象写入（而不是把 JSON 塞成字符串）：工程文件仍可读、可 diff。
    // UiLayout::to_json() 已经过解析器验证，这里复用同一解析器转回 Json 树，
    // 避免为"嵌套序列化"再写一套字段搬运代码（也就没有第二份字段清单会漂移）。
    {
        Json ui_node;
        std::string parse_error;
        if (gal::core::JsonParser::parse(project.ui.to_json(), &ui_node, &parse_error)) {
            root.set("ui", std::move(ui_node));
        }
    }
    return gal::core::json_dump(root);
}

bool project_from_json(const std::string& text, Project* out, std::string* error) {
    if (out == nullptr) return false;
    Json root;
    if (!gal::core::JsonParser::parse(text, &root, error)) return false;
    if (root.type != Json::Type::Object) {
        if (error) *error = "工程根节点必须是对象";
        return false;
    }

    Project p;
    p.name = root.find("name") ? root.find("name")->as_string("未命名工程") : "未命名工程";
    p.version = root.find("version") ? root.find("version")->as_string("1.0") : "1.0";
    p.entry_scene = root.find("entry_scene") ? root.find("entry_scene")->as_string() : "";

    if (const Json* vars = root.find("initial_variables")) {
        if (vars->type == Json::Type::Object) {
            for (const auto& kv : vars->members) {
                p.initial_variables[kv.first] = kv.second.as_string();
            }
        }
    }
    if (const Json* resources = root.find("resources")) {
        if (resources->type == Json::Type::Array) {
            for (const auto& item : resources->items) {
                Resource r;
                r.id = item.find("id") ? item.find("id")->as_string() : "";
                r.path = item.find("path") ? item.find("path")->as_string() : "";
                r.type = item.find("type") ? item.find("type")->as_string() : "";
                p.resources.push_back(std::move(r));
            }
        }
    }

    // 角色设定表：缺失（老工程）就是空表，不报错——对白 speaker 仍是自由文本，
    // 缺角色表只影响"说话人下拉候选"与"姓名着色"，不影响剧情加载（向后兼容）。
    if (const Json* characters = root.find("characters")) {
        if (characters->type == Json::Type::Array) {
            for (const auto& item : characters->items) {
                Character c;
                c.id = item.find("id") ? item.find("id")->as_string() : "";
                c.name = item.find("name") ? item.find("name")->as_string() : "";
                c.color = item.find("color") ? item.find("color")->as_string() : "";
                c.sprite = item.find("sprite") ? item.find("sprite")->as_string() : "";
                c.description = item.find("description")
                    ? item.find("description")->as_string() : "";
                p.characters.push_back(std::move(c));
            }
        }
    }
    if (const Json* scenes = root.find("scenes")) {
        if (scenes->type != Json::Type::Array) {
            if (error) *error = "scenes 必须是数组";
            return false;
        }
        for (const auto& sj : scenes->items) {
            Scene s;
            s.id = sj.find("id") ? sj.find("id")->as_string() : "";
            s.title = sj.find("title") ? sj.find("title")->as_string() : "";
            s.entry_node = sj.find("entry_node") ? sj.find("entry_node")->as_string() : "";
            if (const Json* nodes = sj.find("nodes")) {
                if (nodes->type != Json::Type::Array) {
                    if (error) *error = "scene.nodes 必须是数组";
                    return false;
                }
                for (const auto& nj : nodes->items) {
                    Node n;
                    if (!json_to_node(nj, &n, error)) return false;
                    s.nodes.push_back(std::move(n));
                }
            }
            p.scenes.push_back(std::move(s));
        }
    }

    // 界面布局：缺失（老工程）就是默认外观；解析失败只丢界面定制、不影响剧情加载，
    // 因此这里刻意不返回 false——把损坏的 ui 段变成"打不开工程"是不可接受的降级。
    if (const Json* ui_node = root.find("ui")) {
        const std::string ui_text = gal::core::json_dump(*ui_node);
        std::string ui_error;
        if (!p.ui.from_json(ui_text, &ui_error)) {
            p.ui = gal::ui::UiLayout::default_layout();
        }
    }

    // IR 版本门：解析完成后按 JSON 的 version 字段决定是否需要迁移。
    // 未来版本直接拒绝；旧版本逐级升级到 kCurrentIrVersion。
    {
        const int from_version = parse_version(p.version);
        if (from_version > kCurrentIrVersion) {
            if (error) *error = "工程版本过新: " + p.version;
            return false;
        }
        if (from_version < kCurrentIrVersion
            && !migrate_project(&p, from_version, error)) {
            return false;
        }
    }

    *out = std::move(p);
    return true;
}

bool project_save(const Project& project, const std::string& path, std::string* error) {
    // 中文工程路径：走 write_file_utf8（Windows 用 CreateFileW 宽字符，绕开 MSVC 静态
    // CRT 的 ofstream 宽路径 bug——实测 Release + 中文路径下 ofstream 打不开）。
    const std::string text = project_to_json(project);
    std::vector<unsigned char> bytes(text.begin(), text.end());
    if (!gal::util::write_file_utf8(path, bytes)) {
        if (error) *error = "无法写入文件: " + path;
        return false;
    }
    return true;
}

bool project_load(const std::string& path, Project* out, std::string* error) {
    // 同 project_save：中文路径走 read_file_bytes_wide（CreateFileW 宽字符）。
    std::vector<unsigned char> bytes;
    if (!gal::util::read_file_bytes_wide(path, &bytes)) {
        if (error) *error = "无法读取文件: " + path;
        return false;
    }
    const std::string text(bytes.begin(), bytes.end());
    return project_from_json(text, out, error);
}

namespace {

Action act(ActionType type) {
    Action a;
    a.type = type;
    return a;
}

Action say(const std::string& speaker, const std::string& text, const std::string& voice = {}) {
    Action a = act(ActionType::Say);
    a.speaker = speaker;
    a.text = text;
    a.voice = voice;
    return a;
}

Action bg(const std::string& resource) {
    Action a = act(ActionType::Background);
    a.resource_id = resource;
    return a;
}

Action sprite(const std::string& resource, const std::string& slot, double fade_ms = 0.0) {
    Action a = act(ActionType::Sprite);
    a.resource_id = resource;
    a.slot = slot;
    a.fade_ms = fade_ms;
    return a;
}

Action audio(const std::string& channel, const std::string& op, const std::string& resource) {
    Action a = act(ActionType::Audio);
    a.audio_channel = channel;
    a.audio_op = op;
    a.resource_id = resource;
    return a;
}

Action set_var(const std::string& name, const std::string& value) {
    Action a = act(ActionType::SetVariable);
    a.variable_name = name;
    a.variable_value = value;
    return a;
}

Action jump(const std::string& target) {
    Action a = act(ActionType::Jump);
    a.target_node = target;
    return a;
}

// 单个选项：text + 跳转目标。供模板函数组装 Choice 的 choices 列表用。
Choice choice(const std::string& text, const std::string& target) {
    Choice c;
    c.text = text;
    c.target_node = target;
    return c;
}

// 条件分支：表达式为真走 t，否则走 f。引擎 Condition 只有真/假两出口，
// 多路分支靠多个 Condition 串联（模板里演示这个关键范式）。
Action condition(const std::string& expression, const std::string& t,
                 const std::string& f) {
    Action a = act(ActionType::Condition);
    a.expression = expression;
    a.true_node = t;
    a.false_node = f;
    return a;
}

// 标记剧情结束：当前节点到此收尾（结局节点用）。
Action end_node() {
    return act(ActionType::End);
}

} // namespace

Project make_sample_project() {
    Project p;
    p.name = "樱花下的约定";
    p.version = "1.0";
    p.entry_scene = "main";
    p.initial_variables["affection"] = "0";
    p.initial_variables["promise_made"] = "false";

    p.resources = {
        {"bg_rooftop", "Background image/seitokai_hiru.jpg", "image"},
        {"bg_rain", "Background image/seitokai_ame.jpg", "image"},
        {"bg_after", "Background image/seitokai_yugata.jpg", "image"},
        {"bg_street", "Background image/yoru.jpg", "image"},
        {"sprite_sakura", "Character/女主1/VirtualTiesCharacter_01.png", "image"},
        {"sprite_sakura_smile", "Character/女主1/VirtualTiesCharacter_02.png", "image"},
        {"sprite_sakura_sad", "Character/女主1/VirtualTiesCharacter_03.png", "image"},
        {"sprite_sakura_angry", "Character/女主1/VirtualTiesCharacter_04.png", "image"},
        {"sprite_protag", "Character/女主2/VirtualTiesCharacter_05.png", "image"},
        {"sprite_protag_smile", "Character/女主2/VirtualTiesCharacter_06.png", "image"},
        {"bgm_main", "Backmusic/yume.mp3", "audio"},
        {"se_rain", "Backmusic/natsunokiri.mp3", "audio"},
        {"bgm_promise", "Backmusic/seishishitauchu.mp3", "audio"},
    };

    // 角色设定：从 demo/sample_scene.h 的硬编码迁移过来。
    // name 与下方 say("主人公"/"樱") 完全一致——speaker 存的是显示名，见 Character 注释。
    p.characters = {
        {"sakura", "樱", "#ff6f91", "sprite_sakura",
         "女主角。在天台与雨中与主人公立下约定的少女。"},
        {"protagonist", "主人公", "#6fa8ff", "sprite_protag",
         "主角。值日生，总是姗姗来迟。"},
    };

    Scene scene;
    scene.id = "main";
    scene.title = "主线";
    scene.entry_node = "node_01";

    Node n1;
    n1.id = "node_01";
    n1.title = "放学后的天台";
    n1.actions = {
        bg("bg_rooftop"),
        audio("bgm", "play", "bgm_main"),
        sprite("sprite_protag", "left", 600),
        sprite("sprite_sakura", "right", 600),
        say("主人公", "放学后的天台，风里混着樱花的气味。"),
        say("樱", "你来晚了。我以为今天也只有我一个人。", "voice/sakura_01_02.ogg"),
        say("主人公", "抱歉，值日生来了。值得为这么多樱花一直等吗？"),
        say("樱", "值得。因为我想把这一刻，变成我们之间的约定。", "voice/sakura_01_04.ogg"),
        set_var("affection", "1"),
        jump("node_02"),
    };

    Node n2;
    n2.id = "node_02";
    n2.title = "雨中的抉择";
    n2.editor_x = 340.0f;
    n2.actions = {
        bg("bg_rain"),
        audio("sfx", "play", "se_rain"),
        say("主人公", "突然下起雨来。她没有跑，只是抬头看着我。"),
        say("樱", "如果这场雨一直下下去……你愿意和我一起走过去吗？", "voice/sakura_02_02.ogg"),
        act(ActionType::Choice),
    };
    n2.actions.back().choices = {{"答应她", "node_03"}, {"沉默不语", "node_04"}};

    Node n3;
    n3.id = "node_03";
    n3.title = "共同的约定";
    n3.editor_x = 680.0f;
    n3.editor_y = -140.0f;
    n3.actions = {
        set_var("promise_made", "true"),
        bg("bg_after"),
        audio("bgm", "play", "bgm_promise"),
        say("主人公", "我握住她的手：“走吧，我们一起。”", "voice/protag_03_01.ogg"),
        sprite("sprite_sakura_smile", "right", 400),
        say("樱", "她的笑声比雨声还轻，樱花从檐角一片片掉落。", "voice/sakura_03_02.ogg"),
        say("樱", "那就约好了，明年的这一天，我们还在这里见。", "voice/sakura_03_03.ogg"),
        act(ActionType::End),
    };

    Node n4;
    n4.id = "node_04";
    n4.title = "渐行渐远";
    n4.editor_x = 680.0f;
    n4.editor_y = 140.0f;
    Action cond = act(ActionType::Condition);
    cond.expression = "affection >= 1";
    cond.true_node = "node_05";
    cond.false_node = "node_06";
    n4.actions = {
        bg("bg_street"),
        say("主人公", "我只是站在原地，看着她的背影没入雨幕。"),
        sprite("sprite_sakura_sad", "right", 500),
        say("樱", "“没关系。”她回头笑了一下，那笑容却比哪一天都远。", "voice/sakura_04_02.ogg"),
        cond,
    };

    Node n5;
    n5.id = "node_05";
    n5.title = "尾声 · 约定的余温";
    n5.editor_x = 1020.0f;
    n5.editor_y = 240.0f;
    n5.actions = {
        say("主人公", "也许有一天，我会在同一个天台，等到同样的樱花。"),
        act(ActionType::End),
    };

    Node n6;
    n6.id = "node_06";
    n6.title = "尾声 · 雨停之后";
    n6.editor_x = 1020.0f;
    n6.editor_y = 380.0f;
    n6.actions = {
        say("主人公", "雨停了。天台上的樱花，却被风吹落了一地。"),
        act(ActionType::End),
    };

    scene.nodes = {n1, n2, n3, n4, n5, n6};
    p.scenes.push_back(std::move(scene));
    return p;
}

Project make_empty_project(const std::string& name,
                           const std::string& scene_title,
                           bool create_opening_say) {
    Project p;
    p.name = name.empty() ? "未命名工程" : name;
    p.version = "1.0";
    p.entry_scene = "main";
    // characters / resources / initial_variables 保持空：空白工程的起点，
    // 由作者在资源面板 / 角色面板逐步填充。ui 用成员默认值（UiLayout::default_layout）。

    Scene scene;
    scene.id = "main"; // 稳定 id，entry_scene 指向它
    scene.title = scene_title.empty() ? "第一幕" : scene_title;
    scene.entry_node = "node_01";

    Node opening;
    opening.id = "node_01";
    opening.title = scene.title; // 初始节点沿用场景标题，作者可改
    opening.editor_x = 0.0f;
    opening.editor_y = 0.0f;
    if (create_opening_say) {
        // 勾选「创建开场对白示范」：放一句占位对白，打开编辑器就有东西可改。
        // speaker 留空，作者从角色下拉或手输；空 speaker 只触发 Info 级提示，不报错。
        Action say;
        say.type = ActionType::Say;
        say.text = "在此输入开场对白";
        opening.actions.push_back(std::move(say));
    }
    // 未勾选时 actions 为空：校验只会给 Warning「节点没有任何指令」，正好提示作者补内容。

    scene.nodes.push_back(std::move(opening));
    p.scenes.push_back(std::move(scene));
    return p;
}

// 多结局模板：一个可直接改的「好感度 → 3 结局」分支骨架。
// 目标作者：没做过 GAL 的非程序员。它演示三件新手最容易卡住的事——
//   1) 用 SetVariable 累积好感度、Condition 按阈值分流（GAL 分支的灵魂）；
//   2) 多个结局节点各自 End 收尾，而不是所有分支挤在一个节点里；
//   3) 选项既可以直接跳转（本模板用变量累积，更能体现"选择有后果"）。
// 作者从"改一个已经能跑通的成品"起步：把对白换成自己的故事、调阈值、
// 增删选项即可，节点图打开就是一张完整的分支图。
Project make_multi_ending_template() {
    Project p;
    p.name = "多结局模板";
    p.version = "1.0";
    p.entry_scene = "main";
    // 好感度从 0 起，两个选项各 +1，最终 0/1/2 对应三个结局。
    p.initial_variables["affection"] = "0";

    // 两个占位角色：name 与对白 speaker 完全一致（speaker 存的是显示名，见 Character 注释）。
    p.characters = {
        {"heroine", "她", "#ff6f91", "sprite_sakura", "女主角。把对白里的「她」换成你的角色。"},
        {"protagonist", "我", "#6fa8ff", "sprite_protag", "主角。玩家视角。"},
    };

    // 复用示例工程已存在的资源 id（文件真实在 assets/ 里）：
    // 这样模板开箱即用——校验不报「资源不存在」、缩略图能显示真图、F5 能直接跑。
    // 作者替换成自己的素材时，在资源面板改这些条目或换 id 即可。
    p.resources = {
        {"bg_rooftop", "Background image/seitokai_hiru.jpg", "image"},
        {"bg_rain", "Background image/seitokai_ame.jpg", "image"},
        {"sprite_sakura", "Character/女主1/VirtualTiesCharacter_01.png", "image"},
        {"sprite_protag", "Character/女主2/VirtualTiesCharacter_05.png", "image"},
        {"bgm_main", "Backmusic/yume.mp3", "audio"},
        {"se_rain", "Backmusic/natsunokiri.mp3", "audio"},
    };

    Scene scene;
    scene.id = "main";
    scene.title = "多结局故事";
    scene.entry_node = "node_01";

    // node_01 开场：铺背景 / 音乐 / 立绘，给两句示范对白。
    Node n1;
    n1.id = "node_01";
    n1.title = "开场";
    n1.editor_x = 0.0f;
    n1.editor_y = 0.0f;
    n1.actions = {
        bg("bg_rooftop"),
        audio("bgm", "play", "bgm_main"),
        sprite("sprite_sakura", "right", 600),
        say("我", "放学后的咖啡店，她坐在靠窗的位置。"),
        say("她", "你来了。今天……有件事想跟你说。"),
        jump("node_02"),
    };

    // node_02 第二个选择（核心分支）：三个选项各跳到一个「加分」节点，
    // 分别给 affection 加 2 / 1 / 0。这样最终 0/1/2 三档都能触发，三个结局都可达。
    // （第一个选择 node_02 的两个选项先都汇到 node_03，让作者看到"先汇流再分岔"的画法。）
    Node n2;
    n2.id = "node_02";
    n2.title = "选择 · 回应她";
    n2.editor_x = 340.0f;
    n2.editor_y = 0.0f;
    n2.actions = {
        say("我", "我深吸一口气，准备开口。"),
        act(ActionType::Choice),
    };
    n2.actions.back().choices = {choice("认真听她说", "node_03"),
                                 choice("开玩笑岔开", "node_03")};

    // node_03 第一个选择之后、第二个选择之前的过渡：推进剧情到雨中场景。
    Node n3;
    n3.id = "node_03";
    n3.title = "雨中的告白";
    n3.editor_x = 680.0f;
    n3.editor_y = 0.0f;
    n3.actions = {
        bg("bg_rain"),
        audio("sfx", "play", "se_rain"),
        say("她", "其实……我一直想找个人，在雨天里并肩走一段。"),
        say("我", "雨声里，她等着我的回答。"),
        act(ActionType::Choice),
    };
    n3.actions.back().choices = {choice("握住她的手", "node_04"),
                                 choice("沉默不语", "node_05"),
                                 choice("转身离开", "node_06")};

    // 三个「加分」节点：分别给 affection 加 2 / 1 / 0，再全部汇流到 node_07 分流。
    // 这就是"选择有后果"：三个选项走到不同的加分节点，最终好感度 0/1/2 各对应一个结局。
    Node n4;
    n4.id = "node_04";
    n4.title = "加分 · +2（握住她的手）";
    n4.editor_x = 1020.0f;
    n4.editor_y = -160.0f;
    n4.actions = {
        set_var("affection", "2"),
        say("我", "我握住了她的手。她的手心，比雨还凉，却慢慢暖了起来。"),
        jump("node_07"),
    };

    Node n5;
    n5.id = "node_05";
    n5.title = "加分 · +1（沉默不语）";
    n5.editor_x = 1020.0f;
    n5.editor_y = 0.0f;
    n5.actions = {
        set_var("affection", "1"),
        say("我", "我什么也没说。有些话，卡在喉咙里，怎么也吐不出来。"),
        jump("node_07"),
    };

    Node n6;
    n6.id = "node_06";
    n6.title = "加分 · +0（转身离开）";
    n6.editor_x = 1020.0f;
    n6.editor_y = 160.0f;
    n6.actions = {
        set_var("affection", "0"),
        say("我", "我转过身，撑开伞，走进了雨里。"),
        jump("node_07"),
    };

    // node_07 分流：两级 Condition 按 affection 阈值把三个结局串起来。
    // affection 是 0/1/2 三档：>=2 走结局 A；否则 >=1 走结局 B；都不满足走结局 C。
    // 用两个 Condition 而不是一个多路开关，是因为引擎的 Condition 只有真/假两个出口——
    // 这正是要教作者的关键：多路分支靠 Condition 串联（真出口进结局，假出口再判下一个阈值）。
    Node n7;
    n7.id = "node_07";
    n7.title = "好感度分流";
    n7.editor_x = 1360.0f;
    n7.editor_y = 0.0f;
    n7.actions = {
        condition("affection >= 2", "node_08", "node_09"),
    };

    // node_08 结局 A（好结局，affection == 2）：真结局，内容最丰满。
    Node n8;
    n8.id = "node_08";
    n8.title = "结局 A · 雨过天晴";
    n8.editor_x = 1700.0f;
    n8.editor_y = -160.0f;
    n8.actions = {
        audio("bgm", "play", "bgm_main"),
        say("她", "雨停了。你握着我的手，一直没有松开。"),
        say("我", "以后每一天，我都想这样走回去。"),
        act(ActionType::End),
    };

    // node_09 二次分流：到这里的 affection < 2，再判 >= 1 分结局 B / 结局 C。
    Node n9;
    n9.id = "node_09";
    n9.title = "好感度二次分流";
    n9.editor_x = 1360.0f;
    n9.editor_y = 160.0f;
    n9.actions = {
        condition("affection >= 1", "node_10", "node_11"),
    };

    // node_10 结局 B（普通结局，affection == 1）。
    Node n10;
    n10.id = "node_10";
    n10.title = "结局 B · 平行的雨";
    n10.editor_x = 1700.0f;
    n10.editor_y = 160.0f;
    n10.actions = {
        say("她", "雨停了，我们也到了岔路口。"),
        say("我", "也许下次，我会更勇敢一点。"),
        act(ActionType::End),
    };

    // node_11 结局 C（坏结局，affection == 0）。
    Node n11;
    n11.id = "node_11";
    n11.title = "结局 C · 各自的伞";
    n11.editor_x = 1700.0f;
    n11.editor_y = 320.0f;
    n11.actions = {
        say("她", "雨还在下。我们撑着各自的伞，走散在人群里。"),
        say("我", "有些话，终究没能说出口。"),
        act(ActionType::End),
    };

    scene.nodes = {n1, n2, n3, n4, n5, n6, n7, n8, n9, n10, n11};
    p.scenes.push_back(std::move(scene));
    return p;
}

// 画廊 + 存档模板：演示两个"系统怎么接进剧情"的机制（分支本身很简单）。
//   - 画廊(CG 鉴赏)：运行时宿主把 GalleryStore 注入 StoryRunner 后，每次 Background
//     切换会自动 unlock_cg(资源 id)、每个 End 会自动 mark_ending。作者只需在关键
//     节点放不同的背景/立绘资源、给每个结局一个 End，画廊就自动填充——无需手写解锁代码。
//   - 存档：引擎提供 16 槽存档(含自动存档)，玩家在任意对白停点都能存/读，
//     作者无需在剧情里做任何事。
// 分支故意保持极简(一个选项、两条结局)，把注意力放在"系统已接好、开箱即用"上。
Project make_gallery_save_template() {
    Project p;
    p.name = "画廊与存档模板";
    p.version = "1.0";
    p.entry_scene = "main";
    p.initial_variables["affection"] = "0";
    p.characters = {
        {"heroine", "她", "#ff6f91", "sprite_sakura", "女主角。换成你的角色。"},
        {"protagonist", "我", "#6fa8ff", "sprite_protag", "主角。玩家视角。"},
    };
    // 四张不同背景 = 画廊里四个可解锁 CG 条目；两个结局 = 结局表两条。
    p.resources = {
        {"bg_rooftop", "Background image/seitokai_hiru.jpg", "image"},
        {"bg_rain", "Background image/seitokai_ame.jpg", "image"},
        {"bg_after", "Background image/seitokai_yugata.jpg", "image"},
        {"bg_street", "Background image/yoru.jpg", "image"},
        {"sprite_sakura", "Character/女主1/VirtualTiesCharacter_01.png", "image"},
        {"sprite_protag", "Character/女主2/VirtualTiesCharacter_05.png", "image"},
        {"bgm_main", "Backmusic/yume.mp3", "audio"},
    };

    Scene scene;
    scene.id = "main";
    scene.title = "画廊与存档";
    scene.entry_node = "node_01";

    // node_01 开场（解锁 CG#1：bg_rooftop）。
    Node n1;
    n1.id = "node_01";
    n1.title = "开场";
    n1.editor_x = 0.0f;
    n1.editor_y = 0.0f;
    n1.actions = {
        bg("bg_rooftop"),
        audio("bgm", "play", "bgm_main"),
        sprite("sprite_sakura", "right", 600),
        say("她", "和我一起去海边吧。听说那里的黄昏，能把人染成金色。"),
        jump("node_02"),
    };

    // node_02 一个选项：两条路去不同地点（各解锁一张 CG）。
    Node n2;
    n2.id = "node_02";
    n2.title = "选择 · 去哪里";
    n2.editor_x = 340.0f;
    n2.editor_y = 0.0f;
    n2.actions = {
        say("我", "海边啊……那就出发吧。"),
        act(ActionType::Choice),
    };
    n2.actions.back().choices = {choice("先去看夕阳", "node_03"),
                                 choice("先沿着街道走", "node_04")};

    // node_03 分支 A（解锁 CG#2：bg_rain→黄昏路）→ 结局 A。
    Node n3;
    n3.id = "node_03";
    n3.title = "支线 · 黄昏的路";
    n3.editor_x = 680.0f;
    n3.editor_y = -140.0f;
    n3.actions = {
        bg("bg_after"),
        say("我", "我们沿着河堤走到黄昏，天空像被打翻的颜料。"),
        jump("node_05"),
    };

    // node_04 分支 B（解锁 CG#3：bg_street→夜街）→ 结局 B。
    Node n4;
    n4.id = "node_04";
    n4.title = "支线 · 夜色的街";
    n4.editor_x = 680.0f;
    n4.editor_y = 140.0f;
    n4.actions = {
        bg("bg_street"),
        say("我", "我们穿过夜色的商店街，灯一盏盏亮起来。"),
        jump("node_05"),
    };

    // node_05 汇流 → 第二个背景（解锁 CG#4：bg_rain）→ 分流到两个结局。
    Node n5;
    n5.id = "node_05";
    n5.title = "海边 · 黄昏";
    n5.editor_x = 1020.0f;
    n5.editor_y = 0.0f;
    n5.actions = {
        bg("bg_rain"),
        say("她", "到海边了。黄昏把海面染成一片金红。"),
        act(ActionType::Choice),
    };
    n5.actions.back().choices = {choice("陪她看到最后", "node_06"),
                                 choice("提前回去", "node_07")};

    // node_06 结局 A。
    Node n6;
    n6.id = "node_06";
    n6.title = "结局 A · 金色黄昏";
    n6.editor_x = 1360.0f;
    n6.editor_y = -120.0f;
    n6.actions = {
        say("她", "谢谢你陪我看完这场黄昏。"),
        say("我", "明年，我们再来。"),
        end_node(),
    };

    // node_07 结局 B。
    Node n7;
    n7.id = "node_07";
    n7.title = "结局 B · 未尽的黄昏";
    n7.editor_x = 1360.0f;
    n7.editor_y = 120.0f;
    n7.actions = {
        say("她", "你先回去了。我一个人，看完了剩下的黄昏。"),
        say("我", "下次，我会陪你看到最后。"),
        end_node(),
    };

    scene.nodes = {n1, n2, n3, n4, n5, n6, n7};
    p.scenes.push_back(std::move(scene));
    return p;
}

// 选项影响结局模板：演示"选项直接决定走向"这种最直白的分支——不加数值、不累积，
// 每个选项各自通向一个独立展开的结局。与"多结局模板"(数值累积+阈值分流)相对：
// 那个教"选择有累积后果"，这个教"选项即岔路"，作者按剧情需要二选一。
// 三条支线各自独立展开(不同地点/不同氛围)，让作者看到"支线可以很不一样"。
Project make_choice_branching_template() {
    Project p;
    p.name = "选项影响结局模板";
    p.version = "1.0";
    p.entry_scene = "main";
    p.characters = {
        {"heroine", "她", "#ff6f91", "sprite_sakura", "女主角。换成你的角色。"},
        {"protagonist", "我", "#6fa8ff", "sprite_protag", "主角。玩家视角。"},
    };
    p.resources = {
        {"bg_rooftop", "Background image/seitokai_hiru.jpg", "image"},
        {"bg_rain", "Background image/seitokai_ame.jpg", "image"},
        {"bg_after", "Background image/seitokai_yugata.jpg", "image"},
        {"bg_street", "Background image/yoru.jpg", "image"},
        {"sprite_sakura", "Character/女主1/VirtualTiesCharacter_01.png", "image"},
        {"sprite_protag", "Character/女主2/VirtualTiesCharacter_05.png", "image"},
        {"bgm_main", "Backmusic/yume.mp3", "audio"},
    };

    Scene scene;
    scene.id = "main";
    scene.title = "选项影响结局";
    scene.entry_node = "node_01";

    // node_01 开场：抛出核心抉择。
    Node n1;
    n1.id = "node_01";
    n1.title = "开场 · 三岔路口";
    n1.editor_x = 0.0f;
    n1.editor_y = 0.0f;
    n1.actions = {
        bg("bg_rooftop"),
        audio("bgm", "play", "bgm_main"),
        sprite("sprite_sakura", "right", 600),
        say("她", "毕业之后，你打算去哪里？"),
        say("我", "我还没想好。也许……先走一段看看。"),
        act(ActionType::Choice),
    };
    n1.actions.back().choices = {choice("留在故乡", "node_02"),
                                 choice("去远方的城市", "node_03"),
                                 choice("四处旅行", "node_04")};

    // node_02 支线 A：留在故乡 → 结局 A。
    Node n2;
    n2.id = "node_02";
    n2.title = "支线 · 留在故乡";
    n2.editor_x = 400.0f;
    n2.editor_y = -160.0f;
    n2.actions = {
        bg("bg_rain"),
        say("我", "我留了下来，守着这条每天走的老街。"),
        say("她", "那我们就能一直在一起，看每一场雨。"),
        end_node(),
    };

    // node_03 支线 B：去远方 → 结局 B。
    Node n3;
    n3.id = "node_03";
    n3.title = "支线 · 去远方的城市";
    n3.editor_x = 400.0f;
    n3.editor_y = 0.0f;
    n3.actions = {
        bg("bg_after"),
        say("我", "我登上了去远方的列车，把故乡放进了行李箱。"),
        say("她", "我会在这里，等你想回来的时候。"),
        end_node(),
    };

    // node_04 支线 C：四处旅行 → 结局 C。
    Node n4;
    n4.id = "node_04";
    n4.title = "支线 · 四处旅行";
    n4.editor_x = 400.0f;
    n4.editor_y = 160.0f;
    n4.actions = {
        bg("bg_street"),
        say("我", "我背起包，走过一个又一个陌生的城市。"),
        say("她", "旅途中，你会想起谁？"),
        end_node(),
    };

    scene.nodes = {n1, n2, n3, n4};
    p.scenes.push_back(std::move(scene));
    return p;
}

} // namespace gal::ir
