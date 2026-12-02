#include "gal/editor/ui_imgui/widgets_asset.h"

#include "imgui.h"
#include "imgui_stdlib.h"

#include <cstdint>
#include <optional>
#include <string>

namespace gal::editor::ui_imgui {

namespace {

// 缩略图边长（正方形占位）。图片按原比例缩放进这个方块里居中显示。
constexpr float kThumbSize = 40.0f;

// 缺失提示用的红（与资源浏览器、统计条里的"缺失"红保持一致）。
constexpr float kDangerR = 1.0f, kDangerG = 0.45f, kDangerB = 0.45f;

// 缺失时把输入框描边与文字染红的 RAII 小守卫，保证任意退出路径都 Pop 干净。
class DangerStyle {
public:
    DangerStyle() {
        ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(kDangerR, kDangerG, kDangerB, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(kDangerR, 0.6f, 0.6f, 1.0f));
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.5f);
    }
    ~DangerStyle() {
        ImGui::PopStyleVar();
        ImGui::PopStyleColor(2);
    }
};

} // namespace

bool asset_ref_field(const char* label, std::string* resource_id,
                     const gal::ir::Project& project,
                     const AssetThumbnailLookup& thumbnail, const char* id) {
    const gal::ir::Resource* res = find_resource(project, *resource_id);
    // 空 id 视为「尚未设置」，不算缺失；非空但查不到工程资源表才算「资源不存在」。
    const bool missing = !resource_id->empty() && res == nullptr;
    const bool is_audio = res != nullptr && res->type == "audio";

    bool changed = false;
    const std::string before = *resource_id;

    // ---- 第一行：标签 + 输入框（缺失时描边/文字变红）----
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x * 2.0f);
    ImGui::SetNextItemWidth(-1.0f);

    std::optional<DangerStyle> danger;
    if (missing) danger.emplace();

    ImGui::InputText(id, resource_id);
    danger.reset();
    // 手动编辑走「失焦提交」：与剧情编辑的文本时序一致，避免每敲一个字落一条命令。
    if (ImGui::IsItemDeactivatedAfterEdit() && *resource_id != before) changed = true;

    // 输入框本身作为拖放目标：从资源浏览器拖来的资源 id 放上去即完成赋值。
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload =
                ImGui::AcceptDragDropPayload(kResourceDragPayload)) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      payload->DataSize);
            if (*resource_id != dropped) {
                *resource_id = dropped;
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }

    // ---- 第二行：缩略图（图片用真实纹理，音频用音符占位，查不到回退色块）----
    AssetThumbnail tex;
    if (res != nullptr && !is_audio && thumbnail) tex = thumbnail(*resource_id);

    const std::string thumb_id = std::string(id) + "_thumb";
    ImGui::InvisibleButton(thumb_id.c_str(), ImVec2(kThumbSize, kThumbSize));
    const ImVec2 tmin = ImGui::GetItemRectMin();
    const ImVec2 tmax = ImGui::GetItemRectMax();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (is_audio) {
        // 音频资源：柔和占位块 + 用 draw-list 基本图元画一个「音符」图标。
        // 不用 ♪ 字符——默认字体常缺该字形，会渲染成 "?" 反而像报错。
        dl->AddRectFilled(tmin, tmax, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
        dl->AddRect(tmin, tmax, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
        const ImU32 ink = ImGui::GetColorU32(ImGuiCol_Text);
        const float cx = (tmin.x + tmax.x) * 0.5f;
        const float cy = (tmin.y + tmax.y) * 0.5f;
        // 符头：实心椭圆（用圆近似）；符干：竖线；符尾：一小段斜线。
        const float head_r = kThumbSize * 0.13f;
        const ImVec2 head(cx - head_r, cy + head_r * 1.2f);
        dl->AddCircleFilled(head, head_r, ink);
        const float stem_h = kThumbSize * 0.42f;
        dl->AddLine(ImVec2(head.x + head_r * 0.9f, head.y),
                    ImVec2(head.x + head_r * 0.9f, head.y - stem_h), ink, 2.0f);
        dl->AddLine(ImVec2(head.x + head_r * 0.9f, head.y - stem_h),
                    ImVec2(head.x + head_r * 1.9f, head.y - stem_h * 0.6f), ink, 2.0f);
    } else if (tex.valid()) {
        // 图片资源：按原比例缩放进方块居中，纹理查得到就显示真图。
        const float longest = static_cast<float>(
            tex.width > tex.height ? tex.width : tex.height);
        const float scale = (longest > 0.0f) ? (kThumbSize / longest) : 1.0f;
        const float w = static_cast<float>(tex.width) * scale;
        const float h = static_cast<float>(tex.height) * scale;
        const ImVec2 mn(tmin.x + (kThumbSize - w) * 0.5f, tmin.y + (kThumbSize - h) * 0.5f);
        const ImTextureID tid =
            static_cast<ImTextureID>(static_cast<intptr_t>(tex.gl_texture));
        dl->AddImage(tid, mn, ImVec2(mn.x + w, mn.y + h));
        dl->AddRect(tmin, tmax, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
    } else {
        // 占位色块：无纹理 / 未注册 / 解码失败都落这里，稳定不报错。
        dl->AddRectFilled(tmin, tmax, ImGui::GetColorU32(ImGuiCol_FrameBg), 3.0f);
        dl->AddRect(tmin, tmax, ImGui::GetColorU32(ImGuiCol_Border), 3.0f);
    }

    // 缩略图也是拖放目标（放大了可放置区域，拖拽手感更好）。
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload =
                ImGui::AcceptDragDropPayload(kResourceDragPayload)) {
            const std::string dropped(static_cast<const char*>(payload->Data),
                                      payload->DataSize);
            if (*resource_id != dropped) {
                *resource_id = dropped;
                changed = true;
            }
        }
        ImGui::EndDragDropTarget();
    }
    // 悬停提示：显示解析到的路径 / 类型；缺失时给出可操作的修正建议。
    if (ImGui::IsItemHovered()) {
        if (missing) {
            ImGui::SetTooltip("资源不存在：id 不在工程资源表里\n"
                              "从「资源」面板拖一个资源到这里即可修正");
        } else if (res != nullptr) {
            ImGui::SetTooltip("%s\n类型：%s", res->path.c_str(),
                              is_audio ? "音频" : "图片");
        }
    }

    // ---- 缺失提示：紧跟缩略图右侧，红字，让「填错了」在视觉上无法忽略 ----
    if (missing) {
        ImGui::SameLine(0.0f, ImGui::GetStyle().ItemSpacing.x);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(ImVec4(kDangerR, kDangerG, kDangerB, 1.0f), "资源不存在");
    }

    return changed;
}

} // namespace gal::editor::ui_imgui
