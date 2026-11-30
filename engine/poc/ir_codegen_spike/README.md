# A-02 阶段 0 Spike：C++ 编译期 codegen 可行性验证

> **这是 spike，不是落地。** 目标是用最小代码证明「组件 = 结构体 + `static constexpr auto kFields`」
> 这套设计在 **MSVC / C++17** 下真的能编过、能跑、报错可读。**不碰主工程 IR，不碰任何现有源码。**

- 独立目录：`engine/poc/ir_codegen_spike/`
- 独立 CMake 目标：`poc_ir_codegen`
- 复用主工程 `gal::core::Json`（`include/gal/core/json.h` + `src/core/json.cpp`），但**只读不写**

---

## 验证点清单与结论

| # | 验证点 | 结论 | 一句话证据 |
|---|--------|------|-----------|
| 1 | 成员指针派生（`&T::field` 存进 `Field`，取名字/类型/值） | ✅ 成功 | `get_field(obj, f)` 通过 `obj.*(f.pointer)` 访问真实字段值 |
| 2 | constexpr tuple 遍历（`std::apply` + 折叠表达式，C++17/MSVC） | ✅ 成功 | `struct_to_json`/`struct_from_json` 用 `std::apply` 一次遍历 4 个字段 |
| 3 | `to_json` 派生（string/float/bool 自动分派） | ✅ 成功 | SayStep 输出 4 字段 JSON，类型正确（见下） |
| 4 | `from_json` 派生（读回 + 缺字段回退默认值） | ✅ 成功 | 完整 round-trip 断言通过；只给 `speaker` 时其余回退默认值 |
| 5 | `static_assert` 编译期校验（两条坏定义真能编译失败） | ✅ 成功 | 两条都触发 `error C2338`，报错含中文 message（见下） |
| 6 | 与主工程 `Json` 集成（产出能被 `JsonParser` 重解析） | ✅ 成功 | `to_json` 文本经 `json_dump`→`JsonParser::parse` 解析回，取到字段值 |

**总体：6/6 核心机制在 MSVC / C++17 下验证通过。** 但有若干坑（见「坑与注意事项」），落地前必须处理。

---

## 每条结论 + 证据

### 1. 成员指针派生 ✅

`Field` 存 `&SayStep::speaker`（类型 `std::string SayStep::*`），工厂函数从 `&T::member` 自动推导 `Member`：

```cpp
template <typename T, typename Member>
struct Field {
    using MemberPtr = Member T::*;
    MemberPtr pointer;
    const char* name;
    const char* label;
    const char* group;
    int order;
};

template <typename T, typename M>
constexpr Field<T, M> field(M T::* pointer, const char* name,
                            const char* label, const char* group, int order) {
    return {pointer, name, label, group, order};
}
```

运行期访问实例字段（读写都行）：

```cpp
template <typename T, typename M>
const M& get_field(const T& obj, const Field<T, M>& f) {
    return obj.*(f.pointer);          // ← 成员指针解引用，拿到真实字段值
}
// 写访问同理：obj.*(f.pointer) = new_value;  在 struct_from_json 里用到
```

**结论：基石成立。** 成员指针既编译期已知（可参与 constexpr），又能运行期解引用访问值。

### 2. constexpr tuple 遍历 ✅

`kFields` 是 `std::tuple`，用 `std::apply` + 折叠成 `initializer_list` 的展开技巧遍历：

```cpp
template <typename T>
Json struct_to_json(const T& obj) {
    Json out = Json::object();
    std::apply([&](const auto&... fields) {
        (void)std::initializer_list<int>{
            (out.set(fields.name, to_json_value(get_field(obj, fields))), 0)...};
    }, T::kFields);
    return out;
}
```

MSVC/C++17 下编过、跑通。`all_fields_have_label()` 同样用这套遍历做编译期校验（`constexpr` 上下文也 OK）。

### 3. `to_json` 派生 ✅

`to_json_value<V>` 用 `if constexpr` 按类型分派（嵌套结构体递归 / string / bool / integral / float），
未识别类型直接 `static_assert` 编译失败（fail loud）。

**SayStep 实际输出（`json_dump`）：**

```json
{
  "speaker": "绫波",
  "text": "今日はいい天気ですね。",
  "voice": "voice/ay_0042.ogg",
  "volume": 0.800000011920929
}
```

**SetBgStep 实际输出：**

```json
{
  "resource": "bg/school_rooftop.png",
  "fade": 0.3499999940395355,
  "wait": true
}
```

> ⚠️ 注意 `volume` / `fade`：字段是 `float`，`Json::from_number` 转成 `double`，
> `json_dump` 用 `to_chars` 最短往返写出 **float→double 的精确值**（`0.8f` = `0.800000011920929`）。
> 这是主工程 `json.cpp` 的既有行为（保证数值解析回来完全一致），不是 spike 引入的 bug，
> 但落地时若希望工程文件显示 `0.8` 而不是长串小数，需要单独处理 float 精度（见「坑」#3）。

### 4. `from_json` 派生 ✅

`struct_from_json` 逐字段 `j.find(name)`，找到就通过成员指针写回，找不到保留结构体默认值：

```cpp
const Json* node = j.find(fields.name);
if (node != nullptr) {
    obj.*(fields.pointer) = from_json_value(*node, obj.*(fields.pointer));  // 缺省值 = 当前值
}
```

**证据：** 完整 round-trip 断言通过；只喂 `{"speaker": "别的角色"}` 时，
`text`/`voice` 回退空串、`volume` 回退 `1.0f`（结构体默认值），断言全部通过。

### 5. `static_assert` 编译期校验 ✅（两条都真能让坏定义编译失败）

坏定义放在 `spike.cpp` 末尾的 `#if defined(SPIKE_TRIGGER_STATIC_ASSERT)` 块（默认关闭，不污染正常构建）。

**(a) 字段缺 label** → 触发：

```
bad_label.cpp(56): error C2338: static assertion failed: 'MissingLabel: 所有字段必须提供非空 label'
```

**(b) 字段 `min > max`** → 触发：

```
spike.cpp(292): error C2338: static assertion failed: 'BadRange: 字段 min 必须 <= max'
```

> 两条报错都带中文 message、指向精确行号，**报错可读性达标**。
> （上面 (a) 是从最小复现 `bad_label.cpp` 抓的，(b) 是从完整 `spike.cpp -DSPIKE_TRIGGER_STATIC_ASSERT` 抓的；
> 两者在同一 TU 时 MSVC 只报第一条就停，所以分两份抓，见「坑」#4。）

> **诚实补充（spike 抓到的坑）：** 我最初把 (a) 写成 `field(&T::speaker, "speaker")`（2 参版，不给 label），
> 期望 label 为空触发 assert —— 结果**没触发**。因为 2 参 `field()` 把 `label` 默认成 `name`（"speaker"，非空），
> `all_fields_have_label` 判定通过。**这暴露一个设计歧义**：`label` 的「缺省值」到底是
> 「等于 name」还是「空 = 强制填写」？落地前必须定清楚，否则完整性校验会漏判。

### 6. 与主工程 `Json` 集成 ✅

spike 只 `#include "gal/core/json.h"` 并编译主工程 `src/core/json.cpp`，**零改动**。
`to_json` 产出的 JSON 文本经 `json_dump` 序列化后，再用主工程 `JsonParser::parse` 解析回，
成功取到 `speaker` / `volume` 字段值 —— 证明与现有持久化链路（工程态 JSON）兼容。

---

## 产出物清单

```
engine/poc/ir_codegen_spike/
├── README.md        # 本文件：目标 / 验证点结论 / 证据 / 坑
├── spike.cpp        # 全部代码：Field 设施 + to_json/from_json + 组件 + static_assert + main
├── CMakeLists.txt   # 独立目标 poc_ir_codegen，复用主工程 include 与 json.cpp
└── build_poc/       # 构建产物（gitignore，可删）
```

---

## 构建 / 运行命令与输出

**依赖：** MSVC（本机 `G:\Program Files\Microsoft Visual Studio\18\Community`）+ CMake + Ninja。

```bat
:: 在 MSVC 开发者环境下（或先 call vcvars64.bat）
cmake -G Ninja -S engine\poc\ir_codegen_spike -B engine\poc\ir_codegen_spike\build_poc
cmake --build engine\poc\ir_codegen_spike\build_poc
engine\poc\ir_codegen_spike\build_poc\poc_ir_codegen.exe
```

**构建输出：**

```
[1/3] Building CXX object CMakeFiles\poc_ir_codegen.dir\spike.cpp.obj
[2/3] Building CXX object CMakeFiles\poc_ir_codegen.dir\G_\code\galgame02\engine\src\core\json.cpp.obj
[3/3] Linking CXX executable poc_ir_codegen.exe
```

**运行输出：**

```
== SayStep to_json ==
{
  "speaker": "绫波",
  "text": "今日はいい天気ですね。",
  "voice": "voice/ay_0042.ogg",
  "volume": 0.800000011920929
}

[OK] SayStep round-trip 完整一致
[OK] SayStep 缺字段回退默认值

== SetBgStep to_json ==
{
  "resource": "bg/school_rooftop.png",
  "fade": 0.3499999940395355,
  "wait": true
}

[OK] SetBgStep round-trip 完整一致
[OK] to_json 输出可被主工程 JsonParser 重新解析

ALL SPIKE ASSERTIONS PASSED
EXIT=0
```

**触发 static_assert：**

```bat
cmake -G Ninja -S engine\poc\ir_codegen_spike -B build_bad -DSPIKE_TRIGGER_STATIC_ASSERT=ON
cmake --build build_bad
```

报错原文见第 5 节。

---

## 遇到的坑与 MSVC/C++17 特有问题

1. **constexpr 成员指针必须指向 `const` 成员。** C++17 规定 `static constexpr` 对象里的成员指针
   只能取 const 成员的地址。spike 里字段都是普通成员、`field()` 收 `M T::*`（非 const 成员指针），
   而 `kFields` 是 `static constexpr auto` —— 实测**能过**（MSVC 允许从非 const 成员指针隐式转换/常量折叠）。
   但这是踩在标准边缘，落地时建议统一用 `const M T::*` 或干脆用「字段偏移/访问器」规避歧义。

2. **`initializer_list<int>{(..., 0)...}` 展开技巧。** C++17 没有「对 pack 逐个求值且保证顺序」的
   直接语法（折叠表达式只能用一个二元运算符）。这里用逗号表达式塞进 `initializer_list` 强制顺序求值，
   MSVC 下工作正常。更现代的写法是 `std::apply` 内用折叠表达式 + `void` cast，或 C++20 直接用
   模板 lambda；C++17 只能靠这个惯用法。

3. **float 精度长串小数。** 见第 3 节。`float` 字段经 `from_number(double)` 后，
   `json_dump` 会写出 `0.800000011920929`。落地若要工程文件显示 `0.8`，需要给 float 单独走
   「先转 float 再 to_chars」或存 float 分支，否则人工阅读 / git diff 体验差。

4. **同一 TU 内多个 `static_assert` 失败，MSVC 只报第一个。** 完整 `spike.cpp` 带
   `-DSPIKE_TRIGGER_STATIC_ASSERT` 时，两条 assert 都在 `spike::bad` 命名空间、同一编译单元，
   MSVC 报了 (b) 就停了（Ninja 因 obj 失败中断）。要同时看两条得拆成两个文件分别编。
   落地时这不是问题（CI 会逐个修），但「一次看到所有 codegen 校验错误」的体验要靠拆分或改用
   编译期诊断聚合。

5. **`field()` 默认 label = name 造成完整性校验漏判。** 见第 5 节「诚实补充」。
   「label 缺省语义」必须在落地前拍定：要么缺省就等于 name（那就别用它做完整性门槛），
   要么缺省为空并强制 `static_assert` 填写。spike 的校验函数本身没问题，是喂进去的默认值策略有歧义。

6. **`/utf-8` 是硬要求。** 源码含中文注释与中文字段值（"绫波"），MSVC 不加 `/utf-8` 会按系统代码页
   解析破坏语法。CMakeLists 已显式加。这是主工程已有约定，spike 沿用。

7. **exe 被占用导致 LNK1168。** 调试时旧进程没退（assert 弹窗阻塞），重链接报
   「无法打开 poc_ir_codegen.exe 进行写入」。属环境问题非设计问题，记录备查。

---

## 结论：这套 C++ 编译期 codegen 可行吗？

**可行。6 个核心机制全部在 MSVC / C++17 下验证通过**：成员指针派生、constexpr tuple 遍历、
`to_json`/`from_json` 模板派生、`static_assert` 编译期校验、与主工程 `Json` 集成，都能编过、能跑、报错可读。
方案的基石（成员指针既编译期已知又可运行期解引用）在 MSVC 下成立。

**落地前必须处理的点（按优先级）：**

1. **拍定 `label`（及 group/order/default）的缺省语义** —— 现在的 `label=name` 默认会让完整性校验漏判。
2. **决定 constexpr 成员指针的 const 语义**，别踩在标准边缘；必要时改用访问器/偏移。
3. **float 序列化精度**单独处理，否则工程文件会出现 `0.800000011920929` 这类长串。
4. **constexpr 遍历用 `initializer_list` 惯用法**在 C++17 可用；若升级 C++20 可换成更清晰的折叠表达式。
5. **报错可读性**达标，但「一次看到所有 codegen 校验错误」需要把校验拆分或做聚合诊断。

> 未验证 / 超出 spike 范围：嵌套组件的实际递归（`has_k_fields` 分支写了但 spike 只用了扁平字段）、
> 大规模组件的编译期开销、与主工程 IR（`src/ir/`）的对接、IDE 智能提示体验。
> 这些留给 A-02 正式落地阶段。
