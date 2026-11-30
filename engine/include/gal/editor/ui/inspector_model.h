#pragma once

#include "gal/editor/ui/expression.h"
#include "gal/ir/field_meta.h"
#include "gal/ir/value.h"

#include <map>
#include <string>
#include <vector>

namespace gal::editor::ui {

// 被检查对象的快照：类型名 + 字段值
struct ComponentView {
    std::string type_name;
    std::map<std::string, gal::ir::Value> fields;
};

// Inspector 的一行。UI 层只负责渲染它并提交编辑意图，不参与任何条件判断。
struct InspectorRow {
    const gal::ir::FieldMeta* meta = nullptr;
    gal::ir::Value value;
    bool visible = true;
    bool enabled = true;
    bool mixed = false;   // 多选且取值不一致
    bool deprecated = false;
    // 元数据里有该字段、但对象上没有承载者（如节点没有 Say 时 speaker/text/voice）。
    // 必须置灰：否则控件看起来能改、键入却被 set_field 静默丢弃，用户会以为编辑器坏了。
    bool missing = false;
    std::string drawer;   // 解析后的 drawer key
};

struct InspectorModel {
    std::vector<InspectorRow> rows;
    std::size_t total_fields = 0;   // 元数据中的字段总数
    std::size_t shown_fields = 0;   // 经过显隐与搜索过滤后实际展示的字段数
};

// 由元数据构建 Inspector 视图模型。纯逻辑，不依赖 ImGui，可直接单元测试。
class InspectorModelBuilder {
public:
    InspectorModelBuilder(const gal::ir::MetaRegistry& meta, const ExpressionEvaluator& evaluator);

    // objects 为空表示没有选中对象；多选时以第一个对象为准并标记 mixed
    InspectorModel build(const std::vector<ComponentView>& objects, const std::string& search = {}) const;

    // 自定义 drawer 优先，其次按字段类型推导
    static std::string resolve_drawer(const gal::ir::FieldMeta& field);

private:
    const gal::ir::MetaRegistry& meta_;
    const ExpressionEvaluator& evaluator_;
};

} // namespace gal::editor::ui
