#pragma once

// ---------------------------------------------------------------------------
// 标准演示场景「樱花下的约定」
//
// 用途：作为 Galgame 引擎的第一个可直接演示内容，提供一组有画面感的角色、
// 对白、分支选项与场景节点数据，外加一份增强版 DialogueLine 组件元数据。
// 编辑器集成后可用它端到端验证以下闭环：
//
//   工程树（选择场景节点/实体）
//     -> 画布预览（显示背景与对白）
//     -> Inspector 编辑（按 FieldMeta 分组、顺序、范围与条件显示字段）
//     -> 撤销重做（SetFieldCommand）
//
// 本文件为纯头文件、header-only：所有数据与函数均为 inline / 函数内静态，
// 可被多个翻译单元直接包含而不产生重复定义。
// ---------------------------------------------------------------------------

#include "gal/ir/field_meta.h"
#include "gal/ir/value.h"

#include <string>
#include <utility>
#include <vector>

namespace gal::editor::demo {

// 角色：id 用于对白 speaker_id，name 为展示名。
struct Character {
    std::string id;
    std::string name;
};

// 一句对白：voice 为语音资源路径，可为空字符串。
struct DialogueLine {
    std::string speaker_id;
    std::string text;
    std::string voice;
};

// 选项：target_node_id 指向跳转的场景节点 id。
struct Choice {
    std::string text;
    std::string target_node_id;
};

// 场景节点：一段连续演出，可带分支选项。
struct SceneNode {
    std::string id;
    std::string title;
    std::string background;
    std::vector<DialogueLine> lines;
    std::vector<Choice> choices;
};

// 示例角色：樱与主人公。
inline const std::vector<Character>& characters() {
    static const std::vector<Character> data = {
        {"sakura", "樱"},
        {"protagonist", "主人公"},
    };
    return data;
}

// 示例场景「樱花下的约定」：天台开场 -> 雨中抉择 -> 两种结局。
inline const std::vector<SceneNode>& scene_nodes() {
    static const std::vector<SceneNode> data = {
        SceneNode{
            "node_01",
            "放学后的天台",
            "scene/rooftop.png",
            {
                {"protagonist",
                 "放学后的天台，风里混着樱花的气味。",
                 "voice/protag_01_01.ogg"},
                {"sakura",
                 "你来晚了。我以为今天也只有我一个人。",
                 "voice/sakura_01_02.ogg"},
                {"protagonist",
                 "抱歉，值日生来了。值得为这么多樱花一直等吗？",
                 ""},
                {"sakura",
                 "值得。因为我想把这一刻，变成我们之间的约定。",
                 "voice/sakura_01_04.ogg"},
            },
            {},
        },
        SceneNode{
            "node_02",
            "雨中的抉择",
            "scene/rooftop_rain.png",
            {
                {"protagonist",
                 "突然下起雨来。她没有跑，只是抬头看着我。",
                 ""},
                {"sakura",
                 "如果这场雨一直下下去……你愿意和我一起走过去吗？",
                 "voice/sakura_02_02.ogg"},
                {"protagonist",
                 "雨点落在手背上，一句话却怎么也说不出口。",
                 ""},
            },
            {
                {"答应她", "node_03"},
                {"沉默不语", "node_04"},
            },
        },
        SceneNode{
            "node_03",
            "共同的约定",
            "scene/after_rain.png",
            {
                {"protagonist",
                 "我握住她的手：“走吧，我们一起。”",
                 "voice/protag_03_01.ogg"},
                {"sakura",
                 "她的笑声比雨声还轻，樱花从檐角一片片掉落。",
                 "voice/sakura_03_02.ogg"},
                {"sakura",
                 "那就约好了，明年的这一天，我们还在这里见。",
                 "voice/sakura_03_03.ogg"},
            },
            {},
        },
        SceneNode{
            "node_04",
            "渐行渐远",
            "scene/rain_street.png",
            {
                {"protagonist",
                 "我只是站在原地，看着她的背影没入雨幕。",
                 ""},
                {"sakura",
                 "“没关系。”她回头笑了一下，那笑容却比哪一天都远。",
                 "voice/sakura_04_02.ogg"},
            },
            {},
        },
    };
    return data;
}

namespace detail {

inline gal::ir::FieldMeta make_field(std::string name,
                                     std::string label,
                                     gal::ir::FieldType type,
                                     std::string group,
                                     int order) {
    gal::ir::FieldMeta field;
    field.name = std::move(name);
    field.label = std::move(label);
    field.type.kind = type;
    field.group = std::move(group);
    field.order = order;
    return field;
}

} // namespace detail

// 增强版 DialogueLine 组件元数据，供 Inspector 展示与编辑。
// 在编辑器硬编码 Demo 的基础上补全了 voice 的 asset_type_filter、speaker/fade 的
// 枚举值、分组与默认值等，便于验证 Inspector 的完整字段能力。
inline gal::ir::ComponentMeta dialogue_component_meta() {
    gal::ir::ComponentMeta meta;
    meta.type_name = "DialogueLine";

    auto text = detail::make_field("text", "对白文本",
                                   gal::ir::FieldType::LocalizedText, "内容", 10);
    text.multiline = true;
    text.custom_editor = "localized_text";
    meta.fields.push_back(std::move(text));

    auto speaker = detail::make_field("speaker", "说话人",
                                      gal::ir::FieldType::Enum, "内容", 20);
    speaker.enum_values = {"sakura", "protagonist"};
    meta.fields.push_back(std::move(speaker));

    auto voice = detail::make_field("voice", "语音",
                                    gal::ir::FieldType::AssetRef, "内容", 30);
    voice.asset_type_filter = "audio";
    meta.fields.push_back(std::move(voice));

    auto font_size = detail::make_field("font_size", "字号",
                                        gal::ir::FieldType::Float, "排版", 10);
    font_size.min = 12.0;
    font_size.max = 72.0;
    font_size.step = 1.0;
    meta.fields.push_back(std::move(font_size));

    auto vertical = detail::make_field("vertical", "竖排",
                                       gal::ir::FieldType::Bool, "排版", 20);
    vertical.default_value = gal::ir::Scalar(false);
    meta.fields.push_back(std::move(vertical));

    auto delay = detail::make_field("delay_ms", "打字间隔",
                                    gal::ir::FieldType::Float, "排版", 30);
    delay.min = 0.0;
    delay.max = 5000.0;
    delay.step = 10.0;
    delay.enable_if = "vertical == false";
    meta.fields.push_back(std::move(delay));

    auto fade = detail::make_field("fade", "淡入淡出",
                                   gal::ir::FieldType::Enum, "演出", 10);
    fade.enum_values = {"none", "fade_in", "fade_out"};
    fade.default_value = gal::ir::Scalar(std::string("none"));
    meta.fields.push_back(std::move(fade));

    return meta;
}

} // namespace gal::editor::demo
