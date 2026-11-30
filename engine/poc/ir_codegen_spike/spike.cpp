// =============================================================================
// A-02 阶段 0 spike：C++ 编译期 codegen 可行性验证（MSVC / C++17）
//
// 目的：证明「组件 = 结构体 + static constexpr auto kFields」这套设计
//       在 MSVC/C++17 下真的能编过、能跑、报错可读。这是 spike，不是落地。
//
// 复用主工程的 gal::core::Json（include/gal/core/json.h），
// 但只 include 头文件 + 编译 src/core/json.cpp，不碰主工程任何源码。
//
// ⚠️ 本文件必须能干净编译通过。故意触发 static_assert 的「坏定义」放在
//    文件末尾的 `#if defined(SPIKE_TRIGGER_STATIC_ASSERT)` 块里（默认关闭），
//    用 -DSPIKE_TRIGGER_STATIC_ASSERT 编译即可看到报错（见 README.md）。
// =============================================================================

#include "gal/core/json.h"

#include <cstdio>
#include <string>
#include <string_view>
#include <tuple>
#include <type_traits>
#include <utility>

namespace spike {

using gal::core::Json;

// -----------------------------------------------------------------------------
// 1. 字段描述设施：Field / field()
//
//    每个字段 = 一个成员指针 &T::member + 编译期元数据。
//    成员指针是整套方案的基石：编译期已知，运行期可访问实例的该字段。
// -----------------------------------------------------------------------------
template <typename T, typename Member>
struct Field {
    // 成员指针类型：T 上指向 Member 的指针。constexpr 成员指针指向的是
    // const 成员（C++17 硬约束），所以实际类型是 `Member T::* const`。
    using MemberPtr = Member T::*;
    MemberPtr pointer;
    const char* name;   // 序列化用的 key
    const char* label;  // 编辑器显示名（空串 = 缺失，会被 static_assert 拦下）
    const char* group;  // Inspector 分组
    int order;          // 显示顺序
};

// 便捷工厂：从 &T::member 推导 Member，name 为必填，label/group/order 可选。
template <typename T, typename M>
constexpr Field<T, M> field(M T::* pointer, const char* name) {
    return {pointer, name, name, "", 0};
}
template <typename T, typename M>
constexpr Field<T, M> field(M T::* pointer, const char* name,
                            const char* label) {
    return {pointer, name, label, "", 0};
}
template <typename T, typename M>
constexpr Field<T, M> field(M T::* pointer, const char* name,
                            const char* label, const char* group, int order) {
    return {pointer, name, label, group, order};
}

// -----------------------------------------------------------------------------
// 2. 成员指针派生：编译期取字段名 / 字段类型 / 运行期取字段值
// -----------------------------------------------------------------------------

// 从 Field<T,M> 里取出成员指针，进而取到「字段值的类型」
template <typename T, typename M>
struct field_traits {
    using member_ptr = typename Field<T, M>::MemberPtr;
    using value_type = M;
};

// 运行期：通过成员指针访问实例字段（读）
template <typename T, typename M>
const M& get_field(const T& obj, const Field<T, M>& f) {
    return obj.*(f.pointer);
}

// -----------------------------------------------------------------------------
// 3. constexpr tuple 遍历（std::apply + 折叠表达式，C++17 / MSVC）
// -----------------------------------------------------------------------------

// 编译期探测：类型是否有 kFields（用于递归处理嵌套结构体）
template <typename...>
using void_t = void;
template <typename T, typename = void>
struct has_k_fields : std::false_type {};
template <typename T>
struct has_k_fields<T, void_t<decltype(T::kFields)>> : std::true_type {};

// 编译期校验：所有字段 label 非空（完整性检查，见第 5 节）
template <typename T>
constexpr bool all_fields_have_label() {
    bool ok = true;
    std::apply(
        [&](const auto&... fields) {
            (void)std::initializer_list<int>{
                ((ok = ok && (fields.label != nullptr && fields.label[0] != '\0')),
                 0)...};
        },
        T::kFields);
    return ok;
}

// -----------------------------------------------------------------------------
// 4. to_json / from_json 派生
// -----------------------------------------------------------------------------

// 单个值 → Json：按字段值的实际类型分派
template <typename V>
Json to_json_value(const V& v) {
    // 嵌套结构体：递归走它自己的 kFields（若有的话）
    if constexpr (has_k_fields<V>::value) {
        return struct_to_json(v);
    } else if constexpr (std::is_same_v<V, std::string>) {
        return Json::string(v);
    } else if constexpr (std::is_same_v<V, bool>) {
        return Json::from_bool(v);
    } else if constexpr (std::is_integral_v<V>) {
        return Json::from_number(static_cast<double>(v));
    } else if constexpr (std::is_floating_point_v<V>) {
        return Json::from_number(static_cast<double>(v));
    } else {
        // 不认识的类型：直接编译失败，强迫开发者补一条分支（fail loud）
        static_assert(sizeof(V) == 0,
                      "spike: 该字段类型没有对应的 to_json 分支，请扩展 to_json_value()");
        return Json{};
    }
}

// 单个值 ← Json：带缺字段回退默认值
template <typename V>
V from_json_value(const Json& j, const V& fallback) {
    if constexpr (has_k_fields<V>::value) {
        V out{};
        struct_from_json(out, j);
        return out;
    } else if constexpr (std::is_same_v<V, std::string>) {
        return j.as_string(fallback);
    } else if constexpr (std::is_same_v<V, bool>) {
        return j.as_bool(fallback);
    } else if constexpr (std::is_integral_v<V>) {
        const double n = j.as_number(static_cast<double>(fallback));
        return static_cast<V>(n);
    } else if constexpr (std::is_floating_point_v<V>) {
        return static_cast<V>(j.as_number(static_cast<double>(fallback)));
    } else {
        static_assert(sizeof(V) == 0,
                      "spike: 该字段类型没有对应的 from_json 分支");
        return fallback;
    }
}

// 遍历 kFields 生成 Object
template <typename T>
Json struct_to_json(const T& obj) {
    Json out = Json::object();
    std::apply(
        [&](const auto&... fields) {
            // 折叠表达式：对每个字段 out.set(name, to_json_value(value))
            (void)std::initializer_list<int>{
                (out.set(fields.name, to_json_value(get_field(obj, fields))), 0)...};
        },
        T::kFields);
    return out;
}

// 遍历 kFields 从 Object 读回，缺字段回退默认值
template <typename T>
void struct_from_json(T& obj, const Json& j) {
    std::apply(
        [&](const auto&... fields) {
            (void)std::initializer_list<int>{
                ([&] {
                    const Json* node = j.find(fields.name);
                    if (node != nullptr) {
                        // 成员指针写访问：需要非 const 引用
                        obj.*(fields.pointer) =
                            from_json_value(*node, obj.*(fields.pointer));
                    }
                }(),
                 0)...};
        },
        T::kFields);
}

// 对外统一入口
template <typename T>
Json to_json(const T& obj) {
    return struct_to_json(obj);
}
template <typename T>
T from_json(const Json& j) {
    T out{};
    struct_from_json(out, j);
    return out;
}

// -----------------------------------------------------------------------------
// 真实组件定义：SayStep / SetBgStep
// -----------------------------------------------------------------------------

struct SayStep {
    std::string speaker;
    std::string text;
    std::string voice;
    float volume = 1.0f;

    static constexpr auto kFields = std::tuple{
        field<SayStep>(&SayStep::speaker, "speaker", "说话人", "对话", 0),
        field<SayStep>(&SayStep::text, "text", "台词", "对话", 1),
        field<SayStep>(&SayStep::voice, "voice", "语音", "音频", 2),
        field<SayStep>(&SayStep::volume, "volume", "音量", "音频", 3),
    };
};

struct SetBgStep {
    std::string resource;
    float fade = 0.0f;
    bool wait = true;

    static constexpr auto kFields = std::tuple{
        field<SetBgStep>(&SetBgStep::resource, "resource", "资源", "背景", 0),
        field<SetBgStep>(&SetBgStep::fade, "fade", "淡入秒数", "转场", 1),
        field<SetBgStep>(&SetBgStep::wait, "wait", "等待完成", "转场", 2),
    };
};

// 组件必须通过完整性校验：label 非空
static_assert(all_fields_have_label<SayStep>(),
              "SayStep: 所有字段必须提供非空 label");
static_assert(all_fields_have_label<SetBgStep>(),
              "SetBgStep: 所有字段必须提供非空 label");

}  // namespace spike

// =============================================================================
// ⚠️ 故意触发的 static_assert（默认编译时不启用）
//    用 -DSPIKE_TRIGGER_STATIC_ASSERT 编译可看到报错原文（README.md 有贴）。
//    正常构建时这块不参与编译，保证 spike 能干净通过。
// =============================================================================
#if defined(SPIKE_TRIGGER_STATIC_ASSERT)

namespace spike::bad {

// (a) 坏定义一：字段缺 label（label 显式留空串 —— 模拟忘记填编辑器显示名）
struct MissingLabel {
    std::string speaker;

    static constexpr auto kFields = std::tuple{
        field<MissingLabel>(&MissingLabel::speaker, "speaker", ""),  // label 为空
    };
};
static_assert(all_fields_have_label<MissingLabel>(),
              "MissingLabel: 所有字段必须提供非空 label");  // ← 应当编译失败

// (b) 坏定义二：字段带 min/max 且 min > max（另一类编译期约束）
template <typename T, typename M>
struct RangedField {
    using MemberPtr = M T::*;
    MemberPtr pointer;
    const char* name;
    const char* label;
    double min;
    double max;
};
template <typename T, typename M>
constexpr RangedField<T, M> ranged_field(M T::* pointer, const char* name,
                                         const char* label, double min,
                                         double max) {
    return {pointer, name, label, min, max};
}
template <typename T>
constexpr bool ranges_valid() {
    bool ok = true;
    std::apply(
        [&](const auto&... fs) {
            (void)std::initializer_list<int>{
                ((ok = ok && (fs.min <= fs.max)), 0)...};
        },
        T::kFields);
    return ok;
}
struct BadRange {
    float speed;

    static constexpr auto kFields = std::tuple{
        ranged_field<BadRange>(&BadRange::speed, "speed", "速度",
                               /*min*/ 10.0, /*max*/ 1.0),  // min > max
    };
};
static_assert(ranges_valid<BadRange>(),
              "BadRange: 字段 min 必须 <= max");  // ← 应当编译失败

}  // namespace spike::bad
#endif  // SPIKE_TRIGGER_STATIC_ASSERT

// -----------------------------------------------------------------------------
// main：to_json → 打印 → from_json → round-trip 断言
// -----------------------------------------------------------------------------
#include <cassert>
#include <cmath>
#include <iostream>

int main() {
    using namespace spike;

    // --- SayStep ---
    SayStep say;
    say.speaker = "绫波";
    say.text    = "今日はいい天気ですね。";  // UTF-8 中文/日文，验证 /utf-8 编译
    say.voice   = "voice/ay_0042.ogg";
    say.volume  = 0.8f;

    const Json j_say = to_json(say);
    const std::string dumped = gal::core::json_dump(j_say);
    std::cout << "== SayStep to_json ==\n" << dumped << "\n\n";

    // from_json：完整读回
    SayStep back = from_json<SayStep>(j_say);
    assert(back.speaker == say.speaker);
    assert(back.text == say.text);
    assert(back.voice == say.voice);
    assert(back.volume == say.volume);
    std::cout << "[OK] SayStep round-trip 完整一致\n";

    // from_json：缺字段回退默认值（只给 speaker）
    const char* partial_text = R"({"speaker": "别的角色"})";
    Json partial;
    std::string err;
    assert(gal::core::JsonParser::parse(partial_text, &partial, &err));
    SayStep partial_back = from_json<SayStep>(partial);
    assert(partial_back.speaker == "别的角色");
    assert(partial_back.text == "");          // 缺失 → 默认空
    assert(partial_back.voice == "");         // 缺失 → 默认空
    assert(partial_back.volume == 1.0f);      // 缺失 → 默认 1.0f（结构体默认值）
    std::cout << "[OK] SayStep 缺字段回退默认值\n";

    // --- SetBgStep ---
    SetBgStep bg;
    bg.resource = "bg/school_rooftop.png";
    bg.fade     = 0.35f;
    bg.wait     = true;

    const Json j_bg = to_json(bg);
    std::cout << "\n== SetBgStep to_json ==\n" << gal::core::json_dump(j_bg) << "\n\n";

    SetBgStep bg_back = from_json<SetBgStep>(j_bg);
    assert(bg_back.resource == bg.resource);
    assert(bg_back.fade == bg.fade);
    assert(bg_back.wait == bg.wait);
    std::cout << "[OK] SetBgStep round-trip 完整一致\n";

    // --- 与主工程 json_dump 解析兼容性 ---
    // 把 to_json 产出的 JSON 文本用主工程 JsonParser 再解析一遍，
    // 证明 spike 序列化结果与现有持久化链路兼容。
    Json reparsed;
    const bool ok = gal::core::JsonParser::parse(dumped, &reparsed, &err);
    assert(ok);
    assert(reparsed.find("speaker") != nullptr);
    assert(reparsed.find("volume") != nullptr);
    // volume 是 float，经 to_chars 最短往返会写成 0.800000011920929（0.8f 的精确
    // double 值），所以这里用容差比较而不是 ==。
    assert(std::abs(reparsed.find("volume")->as_number() - 0.8) < 1e-6);
    std::cout << "[OK] to_json 输出可被主工程 JsonParser 重新解析\n";

    std::cout << "\nALL SPIKE ASSERTIONS PASSED\n";
    return 0;
}
