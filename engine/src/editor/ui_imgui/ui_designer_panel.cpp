#include "gal/editor/ui_imgui/ui_designer_panel.h"

#include "gal/editor/core/ui_layout_command.h"
#include "gal/game/game_draw.h"
#include "gal/game/game_page.h"
#include "gal/game/save_system.h"
#include "gal/game/ui_kit.h"
#include "gal/util/color_util.h"

#include "imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gal::editor::ui_imgui {
namespace {

constexpr float kStageAspect = 16.0f / 9.0f;
// 属性面板 X/Y/W/H 的像素换算基准：底层 rect 存的是相对 16:9 舞台的归一化量（0..2），
// 作者关心的是"元素在 1280×720 舞台上的像素位置"，故显示与编辑都换算成 720p 像素。
// 只改显示/编辑单位，存储语义与 JSON 格式仍是归一化，不改 rect 的含义。
constexpr float kDesignStageW = 1280.0f;
constexpr float kDesignStageH = 720.0f;
// 预览固定画 3 个按钮；选中框与命中判定也按 3 个算，两边必须是同一个常数。
constexpr int kChoicePreviewCount = 3;

constexpr float kHandleHalf = 4.0f;    // 手柄方块半宽（8px 见方）
constexpr float kResizeGrabPx = 12.0f; // 手柄命中放宽到 12px，避免"看得见点不中"
constexpr float kMinElementPx = 8.0f;
constexpr float kChoiceHintGapPx = 6.0f; // 操作提示与选项组底边的间距

constexpr const char* kSampleName = "樱";
constexpr const char* kSampleLineA = "示例对白：樱花落下的速度，";
constexpr const char* kSampleLineB = "是每秒五厘米。";
constexpr const char* kChoiceLabels[kChoicePreviewCount] = {"选项一", "选项二", "选项三"};
constexpr const char* kChoiceHintText = "↑↓ 选择 · Enter 确认 · 鼠标点击";

// 五个默认屏幕：列表按这个固定顺序展示（按 screen.id 取数据，顺序不跟随 JSON）。
constexpr int kScreenCount = 5;
const char* const kScreenIds[kScreenCount] = {
    gal::ui::screen_ids::kTitle, gal::ui::screen_ids::kPause, gal::ui::screen_ids::kSave,
    gal::ui::screen_ids::kSettings, gal::ui::screen_ids::kBacklog};
// 运行时由存档状态提供、屏幕数据里没有的示例值：只用于舞台预览，不写入工程。
constexpr const char* kContinueSampleHint = "11-26 00:12";
constexpr const char* kSlotSampleStamp = "11-26 00:12";
constexpr const char* kSlotSamplePreview = "示例存档：樱花章";

// 危险 / 提醒文字不跟随主题：越界提示在任何配色下都必须一眼看见。
const ImVec4 kDangerColor(1.0f, 0.40f, 0.40f, 1.0f);
const ImVec4 kWarnColor(0.98f, 0.80f, 0.36f, 1.0f);

ImU32 to_imgui_color(std::uint32_t rgba) { return gal::util::theme_to_imcol32(rgba); }

// 只压亮度、保留 alpha：预览里「返回」在运行时是 45% 亮度的禁用观感，
// 内嵌编辑器必须画成同一档，否则作者会以为它可点。
// 运行时的 scaled_rgb 是 runtime_stage.cpp 的私有实现，这里只是同一条换算，不改它的可见性。
ImU32 scaled_rgb(ImU32 color, float scale) {
    const int a = static_cast<int>((color >> IM_COL32_A_SHIFT) & 0xFFu);
    const int r = static_cast<int>(((color >> IM_COL32_R_SHIFT) & 0xFFu) * scale);
    const int g = static_cast<int>(((color >> IM_COL32_G_SHIFT) & 0xFFu) * scale);
    const int b = static_cast<int>(((color >> IM_COL32_B_SHIFT) & 0xFFu) * scale);
    return IM_COL32(r, g, b, a);
}

// 图标占位：功能栏 / 快捷列的图标绘制是 runtime_stage.cpp 的私有函数，
// 设计器既不复制那段代码、也不把它提到公共头文件，只画一个细线方框示意
// "这里有一个该尺寸的图标"。20px 正是 720p 舞台下的图标带尺寸（quickbar 0.40h、
// rail 0.55h 都≈20），格子比它还小时按 item_h 收一收，避免框出格子外。
float icon_placeholder_half(float item_h) {
    return std::max(std::min(20.0f, item_h * 0.9f), 3.0f) * 0.5f;
}

void draw_icon_placeholder(ImDrawList* dl, const ImVec2& center, float item_h, ImU32 color) {
    const float half = icon_placeholder_half(item_h);
    dl->AddRect(ImVec2(center.x - half, center.y - half),
                ImVec2(center.x + half, center.y + half), color, 0.0f, 0, 1.0f);
}

// ColorEdit4 的 0..1 RGBA -> Theme 的 0xRRGGBBAA。
// 这是 gal::util::theme_to_imvec4 的逆运算：两边的通道顺序/归一化必须成对修改，
// 只改一边会出现"选完颜色再打开色盘，数值悄悄偏了一档"。
std::uint32_t vec4_to_hex(const float* color) {
    // 四通道统一四舍五入到 0..255：alpha 在最低位，漏掉它就会变成"颜色对、全透明"。
    const auto quantize = [](float value) {
        return static_cast<std::uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
    };
    return (quantize(color[0]) << 24) | (quantize(color[1]) << 16) | (quantize(color[2]) << 8) |
           quantize(color[3]);
}

// 元素字号：0 表示自动。必须调 auto_font_size（运行时同一份实现）——
// 面板原先自造的 0.036 比例会让对白预览比实机小约 14%，作者按预览调出来的字号上机就变。
float preview_font_size(const gal::ui::UiElement& element, float stage_h) {
    const float px = element.font_size > 0.0f ? gal::ui::scale_px(element.font_size, stage_h)
                                              : gal::ui::auto_font_size(element.id, stage_h);
    return std::max(px, 4.0f);
}

// 设计器里唯一的元素矩形：选中框、四角手柄、拖动命中、缩放命中、光标反馈全部用它。
//   - choice.list 取 3 个预览按钮的并集：list 自身 rect.h 通常为 0（只有底边有语义），
//     拿 resolve_rect 画选框会落在按钮下方约 209px，拖动首帧还会让整组上跳（R1）。
//   - 姓名框 w==0（按内容自适应）：按 runtime_stage.cpp 的 name_w 同一条规则量出宽度
//     （12% 舞台宽下限、文字宽 + 两侧内边距），否则 0 宽选框既看不见也点不中。
gal::ui::PixelRect visual_rect(const gal::ui::UiElement& element, float stage_w, float stage_h) {
    gal::ui::PixelRect rect =
        gal::ui::element_visual_rect(element, stage_w, stage_h, kChoicePreviewCount);
    if (element.id == gal::ui::ui_ids::kNameBox && rect.w <= 0.0f) {
        const float pad_x = gal::ui::scale_px(element.style.padding_x, stage_h);
        const float text_w = ImGui::GetFont()
                                 ->CalcTextSizeA(preview_font_size(element, stage_h), FLT_MAX,
                                                 0.0f, kSampleName)
                                 .x;
        rect.w = std::max(stage_w * 0.12f, text_w + pad_x * 2.0f);
    }
    return rect;
}

// 把"矩形左上角"反解回 element.rect。
// rect.x/y 对解算结果只是平移关系（BottomCenter 的 y 是底边也一样），
// 所以拿"元素在原点处的矩形"当基准算差值即可，anchor 语义仍然只有 ui_layout 一份实现。
// choice.list 也因此不会出现"把并集左上角直接写进 rect.y"导致的整组上跳。
void set_visual_origin(gal::ui::UiElement& element, float px, float py, float stage_w,
                       float stage_h) {
    if (stage_w <= 0.0f || stage_h <= 0.0f) return;
    gal::ui::UiElement probe = element;
    probe.rect.x = 0.0f;
    probe.rect.y = 0.0f;
    const gal::ui::PixelRect base = visual_rect(probe, stage_w, stage_h);
    element.rect.x = (px - base.x) / stage_w;
    element.rect.y = (py - base.y) / stage_h;
}

// 缩放：只动右下角。两个特例都不能省：
//   1. w==0 的自适应元素（姓名框）只允许改 h——把 w 实体化等于替作者永久关掉自适应；
//   2. choice.list 的并集高度由 item_height*count 决定、与 rect.h 无关，
//      竖直位移必须换算进 item_height，否则拖手柄时框纹丝不动（写 rect.h 还会让整组下跳一个框高）。
void resize_element(gal::ui::UiElement& element, const gal::ui::PixelRect& start, float dx,
                    float dy, float stage_w, float stage_h) {
    const float target_w = std::max(start.w + dx, kMinElementPx);
    const float target_h = std::max(start.h + dy, kMinElementPx);

    // 窗口元素的尺寸在 window_*_px（720p 基准像素），rect.w/h 只留给旧数据兜底。
    // 绝不能把 760 写进 rect.w：那会让归一化几何与像素尺寸各说各话，
    // 缩放时窗口中心漂移、下一次 clamp 还会把 rect.w 夹到 2.0。
    if (gal::ui::is_window_element(element.id)) {
        const float to_720 = stage_h > 0.0f ? 720.0f / stage_h : 1.0f;
        element.window_w_px = std::clamp(target_w * to_720, 1.0f, 4096.0f);
        element.window_h_px = std::clamp(target_h * to_720, 1.0f, 4096.0f);
        // 拖右下角时左上角不动：ui_layout 的 anchor 已经把 pivot 算进 resolve_window_rect，
        // 这里用同一条反解规则回放即可（不能写 rect.w/h）。
        set_visual_origin(element, start.x, start.y, stage_w, stage_h);
        return;
    }

    if (element.id == gal::ui::ui_ids::kChoiceList) {
        if (element.rect.w > 0.0f) element.rect.w = target_w / stage_w;
        const float gap_px =
            element.item_gap > 0.0f ? gal::ui::scale_px(element.item_gap, stage_h) : 0.0f;
        const float total_gap = gap_px * static_cast<float>(kChoicePreviewCount - 1);
        const float item_h_px = std::max(
            (target_h - total_gap) / static_cast<float>(kChoicePreviewCount), kMinElementPx);
        // item_height 存的是 720p 基准像素，这里把当前舞台像素折算回基准值。
        element.item_height = item_h_px * (720.0f / stage_h);
        // 高度变了但底边（rect.y）不该跟着变：重新钉住并集左上角，手柄才会跟着鼠标走。
        set_visual_origin(element, start.x, start.y, stage_w, stage_h);
        return;
    }

    // 自适应宽度不实体化：只改高度，宽度继续跟着文字走。
    if (element.rect.w > 0.0f) element.rect.w = target_w / stage_w;
    element.rect.h = target_h / stage_h;
    // 先定尺寸再反解原点：左上角钉住不动，缩放时不会整块平移。
    set_visual_origin(element, start.x, start.y, stage_w, stage_h);
}

// 非有限值（NaN / Inf）一旦写进工程数据：预览会画出负尺寸矩形、JSON 里会出现 null，
// 而 std::clamp(NaN, lo, hi) 会原样返回 NaN，所以先逐字段把非有限值归零（line_spacing 归 1.45），
// 再由调用方 layout.clamp() 夹区间。拖动过程中每帧都要过一遍，不能只在松手时做。
void sanitize_element(gal::ui::UiElement& element) {
    const auto finite_or = [](float value, float fallback) {
        return std::isfinite(value) ? value : fallback;
    };
    element.rect.x = finite_or(element.rect.x, 0.0f);
    element.rect.y = finite_or(element.rect.y, 0.0f);
    element.rect.w = finite_or(element.rect.w, 0.0f);
    element.rect.h = finite_or(element.rect.h, 0.0f);
    element.font_size = finite_or(element.font_size, 0.0f);
    element.line_spacing = finite_or(element.line_spacing, 1.45f);
    element.item_height = finite_or(element.item_height, 0.0f);
    element.item_gap = finite_or(element.item_gap, 0.0f);
    // 窗口尺寸是像素量，NaN 会绕过 layout.clamp 的 std::clamp 直达 JSON。
    element.window_w_px = finite_or(element.window_w_px, 0.0f);
    element.window_h_px = finite_or(element.window_h_px, 0.0f);

    gal::ui::UiStyle& style = element.style;
    style.fill_alpha = finite_or(style.fill_alpha, 0.0f);
    style.border_alpha = finite_or(style.border_alpha, 0.0f);
    style.text_alpha = finite_or(style.text_alpha, 0.0f);
    style.opacity = finite_or(style.opacity, 0.0f);
    style.border_width = finite_or(style.border_width, 0.0f);
    style.radius_px = finite_or(style.radius_px, 0.0f);
    style.padding_x = finite_or(style.padding_x, 0.0f);
    style.padding_y = finite_or(style.padding_y, 0.0f);
}

// 只夹「被拖的那一个元素」的几何字段：拖动中每帧调用的本是 layout.clamp()（全量遍历
// 所有元素 + 屏幕），而拖动只改当前元素的几何，其余元素不会在这几帧里变脏。
// 这里复用 ui_layout::clamp() 的同一批区间（归一化 0..2 / 720p 像素量），不新造区间，
// 只是范围收窄到单元素；风格字段（alpha / 描边…）拖动中不变，仍交给控件自带的
// AlwaysClamp 与收尾时的 sanitize_element + layout.clamp() 兜住。
void clamp_element_geometry(gal::ui::UiElement& element) {
    const auto sane = [](float value, float fallback = 0.0f) {
        return std::isfinite(value) ? value : fallback;
    };
    gal::ui::UiRect& rect = element.rect;
    rect.x = std::clamp(sane(rect.x), -2.0f, 2.0f);
    rect.y = std::clamp(sane(rect.y), -2.0f, 2.0f);
    rect.w = std::clamp(sane(rect.w), 0.0f, 2.0f);
    rect.h = std::clamp(sane(rect.h), 0.0f, 2.0f);
    // 先夹单值，再保证右/下边界不超出舞台归一化范围（与 ui_layout::clamp 同序）。
    if (rect.x + rect.w > 2.0f) rect.w = std::clamp(2.0f - rect.x, 0.0f, 2.0f);
    if (rect.y + rect.h > 2.0f) rect.h = std::clamp(2.0f - rect.y, 0.0f, 2.0f);
    // 窗口尺寸是 720p 像素量，与归一化 [0,2] 不是一套区间：0 表示未配置须原样保留，
    // 正值单独夹到 [1,4096]，负值按"未配置"归 0（与 ui_layout::clamp_window_px 同一条规则）。
    const float sane_window_w = sane(element.window_w_px);
    const float sane_window_h = sane(element.window_h_px);
    element.window_w_px = sane_window_w > 0.0f ? std::clamp(sane_window_w, 1.0f, 4096.0f) : 0.0f;
    element.window_h_px = sane_window_h > 0.0f ? std::clamp(sane_window_h, 1.0f, 4096.0f) : 0.0f;
    element.item_height = std::clamp(sane(element.item_height), 0.0f, 400.0f);
    element.item_gap = std::clamp(sane(element.item_gap), 0.0f, 400.0f);
}

// 12 个默认元素是否齐全。缺任一就得补：只在 elements 为空时补，会让"删掉一个"变成永久缺项——
// 列表里没有它，作者再也选不中、改不了（S3）。ensure_defaults 幂等，只补缺失项、不动已改的值。
bool has_all_default_elements(const gal::ui::UiLayout& layout) {
    // 手抄 id 列表容易漏：新增 hud.quickbar 后旧工程只补 5 个，
    // 结果"运行时画得出来、设计器里选不到"。新增元素必须同步这里。
    // 顺序与 default_layout() 的 push_back 顺序一致：…choice.list、hud.quickbar、hud.rail、title.menu…
    const char* const ids[] = {gal::ui::ui_ids::kDialogueBox,
                               gal::ui::ui_ids::kNameBox,
                               gal::ui::ui_ids::kDialogueText,
                               gal::ui::ui_ids::kAdvanceHint,
                               gal::ui::ui_ids::kChoiceList,
                               gal::ui::ui_ids::kHudQuickbar,
                               gal::ui::ui_ids::kHudRail,
                               gal::ui::ui_ids::kTitleMenu,
                               gal::ui::ui_ids::kPauseMenu,
                               gal::ui::ui_ids::kSaveWindow,
                               gal::ui::ui_ids::kSettingsWindow,
                               gal::ui::ui_ids::kBacklogWindow};
    for (const char* id : ids) {
        if (layout.find(std::string_view(id)) == nullptr) return false;
    }
    return true;
}

// 五个默认屏幕同样要补齐：只查元素会让"有窗口元素、没屏幕"的老工程
// 停在空数据上，设计器无法编辑条目（运行时靠 screen_or_default 还能画）。
bool has_all_default_screens(const gal::ui::UiLayout& layout) {
    for (const char* id : kScreenIds) {
        if (layout.find_screen(std::string_view(id)) == nullptr) return false;
    }
    return true;
}

const char* nonempty_or(const std::string& text, const char* fallback) {
    return text.empty() ? fallback : text.c_str();
}

// 按 action 在屏幕条目里找标签，与运行时 save_overlay::find_item 同一套规则：
// 自动档是独立的 AutoLoad 动作，不再靠 hint=="auto" 这种展示层标记区分。
// 只查文案，不参与绘制；绘制一律走 ui_kit。
const gal::ui::UiScreenItem* find_screen_item(const gal::ui::UiScreen& screen,
                                              gal::ui::UiAction action) {
    for (const gal::ui::UiScreenItem& item : screen.items) {
        if (gal::ui::ui_action_from_name(item.action) == action) return &item;
    }
    return nullptr;
}

const char* item_label_or(const gal::ui::UiScreenItem* item, const char* fallback) {
    return item != nullptr && !item->label.empty() ? item->label.c_str() : fallback;
}

// 窗口元素 -> 它对应的屏幕。优先按 screen.panel_id 反查（改过 panel_id 也能预览到），
// 找不到再按约定 id 走 screen_or_default（内置默认屏幕，永不空）。
const gal::ui::UiScreen& screen_for_element(const gal::ui::UiLayout& layout,
                                            std::string_view element_id) {
    for (const gal::ui::UiScreen& screen : layout.screens) {
        if (std::string_view(screen.panel_id) == element_id) return screen;
    }
    const char* fallback = gal::ui::screen_ids::kTitle;
    if (element_id == gal::ui::ui_ids::kPauseMenu) fallback = gal::ui::screen_ids::kPause;
    else if (element_id == gal::ui::ui_ids::kSaveWindow) fallback = gal::ui::screen_ids::kSave;
    else if (element_id == gal::ui::ui_ids::kSettingsWindow)
        fallback = gal::ui::screen_ids::kSettings;
    else if (element_id == gal::ui::ui_ids::kBacklogWindow)
        fallback = gal::ui::screen_ids::kBacklog;
    return layout.screen_or_default(fallback);
}

// 屏幕 id -> 默认窗口元素 id。panel_id 缺失/写错时给预览与选中兜底，
// 与 screen_for_element 的反查表必须是同一份映射，避免两处各写一套后错位。
std::string default_window_id_for_screen(std::string_view screen_id) {
    if (screen_id == gal::ui::screen_ids::kTitle) return gal::ui::ui_ids::kTitleMenu;
    if (screen_id == gal::ui::screen_ids::kPause) return gal::ui::ui_ids::kPauseMenu;
    if (screen_id == gal::ui::screen_ids::kSave) return gal::ui::ui_ids::kSaveWindow;
    if (screen_id == gal::ui::screen_ids::kSettings) return gal::ui::ui_ids::kSettingsWindow;
    if (screen_id == gal::ui::screen_ids::kBacklog) return gal::ui::ui_ids::kBacklogWindow;
    return std::string();
}

float sample_value(const gal::ui::UiScreenItem& item) {
    if (!std::isfinite(item.min_value) || !std::isfinite(item.max_value) ||
        item.max_value <= item.min_value) {
        return 0.5f;
    }
    return (item.min_value + item.max_value) * 0.5f;
}

// 设置面板里哪些动作是滑杆：运行时完全按 action 分派（见 game_ui.cpp::
// draw_settings_widgets_impl），item.kind 只是历史数据，不决定实机控件。
bool is_slider_action(gal::ui::UiAction action) {
    switch (action) {
        case gal::ui::UiAction::BgmVolume:
        case gal::ui::UiAction::SfxVolume:
        case gal::ui::UiAction::VoiceVolume:
        case gal::ui::UiAction::TextSpeed:
        case gal::ui::UiAction::AutoDelay:
            return true;
        default:
            return false;
    }
}

// ---------------------------------------------------------------------------
// 全屏页面语言的舞台预览。
//
// 运行时的标题画面 / Esc 暂停 / 存档 / 设置 / 回看已经全部是 begin_page 的
// 全屏页面语言（深蓝底 + 白色大标题/白卡 + 底部白条），不再是浮动胶囊面板。
// 预览不能调 begin_page（它会开 ImGui 窗口），所以只拿 page_metrics 的比例、
// 往 ImDrawList 画同一批图元；条目控件直接复用 page_menu_entry_visual。
// ---------------------------------------------------------------------------

// 页面底色：与 game_page.cpp 的 kPageTop/kPageBottom（#00337E→#011E62）同一组值，
// 不发明第三种蓝；Bare/Overlay 的压暗色也照抄 begin_page 的 IM_COL32(6,42,58,…)。
constexpr ImU32 kPageTopColor = IM_COL32(0, 51, 126, 246);
constexpr ImU32 kPageBottomColor = IM_COL32(1, 30, 98, 246);
constexpr ImU32 kPageBareColor = IM_COL32(6, 42, 58, 244);
constexpr ImU32 kPageOverlayColor = IM_COL32(6, 42, 58, 218);
constexpr ImU32 kBrandCyanColor = gal::game::draw::brand_cyan(236); // Solid 标题带，同 kBrandCyan
constexpr ImU32 kWhiteCardColor = IM_COL32(255, 255, 255, 250);

// 设置卡片行高/行距：game_ui.cpp 的 kSettingsRowH/kSettingsRowGap 同一组值，
// 卡片高度公式 rows*(40+8.8)+pad*2+34+12 也与 draw_settings_window 一致。
constexpr float kSettingsRowH = 40.0f;
constexpr float kSettingsRowGap = 8.8f;

// 深蓝实底页（Blank/Subtle/Solid 家族）：底色渐变 + 顶部高光，两段叠加的
// 色值与顺序照抄 begin_page（水纹省略，预览里不影响辨认）。
void draw_page_blue_base(ImDrawList* dl, const ImVec2& smin, const ImVec2& smax) {
    dl->AddRectFilledMultiColor(smin, smax, kPageTopColor, kPageTopColor, kPageBottomColor,
                                kPageBottomColor);
    dl->AddRectFilledMultiColor(smin, smax, IM_COL32(255, 255, 255, 14),
                                IM_COL32(255, 255, 255, 5), IM_COL32(255, 255, 255, 0),
                                IM_COL32(255, 255, 255, 5));
}

// 白色大标题：begin_page 的同一份排版（大字号 + 宽字距，Subtle 再补下划线）。
void draw_page_title(ImDrawList* dl, const ImVec2& smin, const ImVec2& smax, const char* title,
                     bool underline) {
    if (title == nullptr || title[0] == '\0') return;
    const float w = smax.x - smin.x;
    const float h = smax.y - smin.y;
    const float size = std::clamp(h * 0.078f, 22.0f, 96.0f);
    const ImVec2 pos(smin.x + w * 0.012f, smin.y + h * 0.014f);
    const float tw = gal::game::draw::draw_spaced_text(dl, ImGui::GetFont(), size, pos,
                                                       IM_COL32(255, 255, 255, 255), title,
                                                       size * 0.12f);
    if (underline) {
        dl->AddRectFilled(ImVec2(pos.x, pos.y + size * 0.96f),
                          ImVec2(pos.x + tw, pos.y + size * 0.96f + 2.0f),
                          IM_COL32(255, 255, 255, 150));
    }
}

// 标题 / Esc 菜单：整页页面底 + 居中条目列。条目几何与 title_screen.cpp 的
// entry_layout 同一组公式（w clamp(0.30w,260,460)、h clamp(0.062h,40,56)、
// gap clamp(0.014h,8,18)，列中心 0.62h/0.56h）；条目控件用 page_menu_entry_visual
// （运行时同一颗）。rect 已不影响实机，预览不再画面板矩形本身。
void draw_menu_preview(ImDrawList* dl, const gal::ui::UiScreen& screen, bool title_hint,
                       const ImVec2& smin, const ImVec2& smax) {
    const float stage_w = smax.x - smin.x;
    const float stage_h = smax.y - smin.y;
    if (stage_w < 8.0f || stage_h < 8.0f) return;
    if (title_hint) {
        draw_page_blue_base(dl, smin, smax); // Blank：与 Subtle 同一份深蓝实底
    } else {
        dl->AddRectFilled(smin, smax, kPageOverlayColor); // Overlay：透出游戏画面
    }

    // 暂停菜单：条目上方一行居中的白字屏幕标题（game_menu 的同一组参数）。
    if (!title_hint) {
        const char* label = nonempty_or(screen.title, "菜单");
        const float size = std::clamp(stage_h * 0.036f, 14.0f, 26.0f);
        const float tw = gal::game::draw::text_width(ImGui::GetFont(), size, label) +
                         std::strlen(label) * size * 0.22f;
        gal::game::draw::draw_spaced_text(
            dl, ImGui::GetFont(), size,
            ImVec2(smin.x + (stage_w - tw) * 0.5f, smin.y + stage_h * 0.10f),
            IM_COL32(255, 255, 255, 190), label, size * 0.22f);
    }

    const int n = static_cast<int>(screen.items.size());
    if (n <= 0) return;
    // entry_layout 的公式；舞台极小时宽度再往回收一档，
    // 别让 clamp 的 260 下界把条目推出舞台外。
    const float w = std::min(std::clamp(stage_w * 0.30f, 260.0f, 460.0f),
                             std::max(stage_w - 16.0f, 40.0f));
    const float h = std::clamp(stage_h * 0.062f, 40.0f, 56.0f);
    const float gap = std::clamp(stage_h * 0.014f, 8.0f, 18.0f);
    const float center = stage_h * (title_hint ? 0.62f : 0.56f);
    const float top =
        center - (static_cast<float>(n) * h + static_cast<float>(n - 1) * gap) * 0.5f;
    const float x = smin.x + (stage_w - w) * 0.5f;
    for (int i = 0; i < n; ++i) {
        const gal::ui::UiScreenItem& item = screen.items[i];
        const char* hint = item.hint.empty() ? nullptr : item.hint.c_str();
        // 继续游戏在运行时由存档状态给出时间提示，设计器用示例值示意同样的位置。
        if (title_hint && gal::ui::ui_action_from_name(item.action) == gal::ui::UiAction::Continue &&
            item.hint.empty()) {
            hint = kContinueSampleHint;
        }
        const float y = smin.y + top + (h + gap) * static_cast<float>(i);
        gal::game::page_menu_entry_visual(
            dl, ImVec2(x, y), ImVec2(x + w, y + h), nonempty_or(item.label, "（未命名条目）"),
            hint, false, item.enabled);
    }
}

// 设置：Solid 青色标题带 + 深蓝页面底 + 居中白色圆角卡片，行控件沿用按 action
// 分派的老逻辑画进卡片（行宽 = 卡宽 - pad*2）。卡片公式与 game_ui.cpp::
// draw_settings_window 一致：宽 clamp(0.46w, min(380,w-32), 620)，
// 高 = pad*2 + 控件行数*(40+8.8) + 34 + 12。
void draw_settings_preview(ImDrawList* dl, const gal::ui::Theme& theme,
                           const gal::ui::UiElement& element, const gal::ui::UiScreen& screen,
                           const ImVec2& smin, const ImVec2& smax) {
    const float stage_w = smax.x - smin.x;
    const float stage_h = smax.y - smin.y;
    if (stage_w < 8.0f || stage_h < 8.0f) return;
    draw_page_blue_base(dl, smin, smax);
    const gal::game::PageMetrics m = gal::game::page_metrics(stage_w, stage_h);
    // Solid 标题带 + 反白大标题（begin_page 的 Solid 分支）。
    dl->AddRectFilled(smin, ImVec2(smax.x, smin.y + m.header_h), kBrandCyanColor);
    draw_page_title(dl, smin, smax, nonempty_or(screen.title, "选项设置"), false);

    // 只有控件行参与卡片高度。口径与运行时 is_settings_control 一致：
    // 除 ResetSettings/Close 外的所有动作都占一行（未知动作实机留空行），
    // 空 label 不算（game_ui.cpp:93 的 continue 条件）。
    int rows = 0;
    for (const gal::ui::UiScreenItem& item : screen.items) {
        const gal::ui::UiAction action = gal::ui::ui_action_from_name(item.action);
        if (action != gal::ui::UiAction::ResetSettings
            && action != gal::ui::UiAction::Close && !item.label.empty()) {
            ++rows;
        }
    }
    const float card_w = std::clamp(stage_w * 0.46f, std::min(380.0f, stage_w - 32.0f), 620.0f);
    const float pad = std::max(16.0f, card_w * 0.06f);
    const float need_h = pad * 2.0f +
                         static_cast<float>(rows) * (kSettingsRowH + kSettingsRowGap) + 34.0f +
                         12.0f;
    const float body_top = smin.y + m.header_h;
    // 居中区域到菜单条上缘为止（预览不画状态栏，直接给菜单条留位）。
    const float avail_h = std::max(40.0f, smax.y - m.menu_h - body_top - 12.0f);
    const float card_h = std::min(need_h, avail_h);
    const float card_x = smin.x + (stage_w - card_w) * 0.5f;
    const float card_y = body_top + (avail_h - card_h) * 0.5f;
    const ImVec2 cmin(card_x, card_y);
    const ImVec2 cmax(card_x + card_w, card_y + card_h);
    // 阴影 + 白底：与 draw_settings_window 同一组值。
    dl->AddRectFilled(ImVec2(cmin.x + 4.0f, cmin.y + 5.0f), ImVec2(cmax.x + 4.0f, cmax.y + 5.0f),
                      IM_COL32(0, 0, 0, 56), 8.0f);
    dl->AddRectFilled(cmin, cmax, kWhiteCardColor, 8.0f);

    // 卡片底部按钮区（34px）：恢复默认 / 关闭，仍是元素样式的示意按钮。
    const gal::ui::UiScreenItem* reset = find_screen_item(screen, gal::ui::UiAction::ResetSettings);
    const gal::ui::UiScreenItem* close = find_screen_item(screen, gal::ui::UiAction::Close);
    const float btn_w = std::max(40.0f, (card_w - pad * 2.0f - 12.0f) * 0.5f);
    const float btn_y = cmax.y - pad - 34.0f + 2.0f;
    const float btn_h = 30.0f;
    gal::game::ui_kit::draw_menu_button_visual(
        dl, ImVec2(cmin.x + pad, btn_y), ImVec2(cmin.x + pad + btn_w, btn_y + btn_h), theme,
        element, item_label_or(reset, "恢复默认"), nullptr, false, true);
    gal::game::ui_kit::draw_menu_button_visual(
        dl, ImVec2(cmin.x + pad + btn_w + 12.0f, btn_y),
        ImVec2(cmin.x + pad + btn_w * 2.0f + 12.0f, btn_y + btn_h), theme, element,
        item_label_or(close, "关闭"), nullptr, false, true);

    if (rows <= 0) return;
    const float row_w = card_w - pad * 2.0f;
    const float step = kSettingsRowH + kSettingsRowGap;
    // 条目多时运行时靠卡片内滚动，静态预览则裁在卡片内，不压到底部按钮上。
    dl->PushClipRect(cmin, cmax, true);
    int row = 0;
    for (const gal::ui::UiScreenItem& item : screen.items) {
        const gal::ui::UiAction action = gal::ui::ui_action_from_name(item.action);
        // 与行数统计同口径；未知动作画一行弱化占位，和实机的空行对应。
        if (action == gal::ui::UiAction::ResetSettings
            || action == gal::ui::UiAction::Close || item.label.empty()) {
            continue;
        }
        const bool slider = is_slider_action(action);
        const bool known = slider || action == gal::ui::UiAction::SkipUnread;
        if (!known) {
            const float y = cmin.y + pad + step * static_cast<float>(row);
            dl->AddRectFilled(ImVec2(cmin.x + pad, y),
                              ImVec2(cmin.x + pad + row_w * 0.4f, y + kSettingsRowH),
                              IM_COL32(255, 255, 255, 26), 4.0f);
            ++row;
            continue;
        }
        const float y = cmin.y + pad + step * static_cast<float>(row);
        const ImVec2 bmin(cmin.x + pad, y);
        const ImVec2 bmax(bmin.x + row_w, bmin.y + kSettingsRowH);
        const char* label = nonempty_or(item.label, "（未命名条目）");
        const float value = sample_value(item);
        if (slider) {
            gal::game::ui_kit::draw_slider_visual(dl, bmin, bmax, theme, element, label, value,
                                                  item.min_value, item.max_value, false,
                                                  item.enabled);
        } else {
            gal::game::ui_kit::draw_toggle_visual(dl, bmin, bmax, theme, element, label,
                                                  value > item.min_value, false, item.enabled);
        }
        ++row;
    }
    dl->PopClipRect();
}

// 存档：Subtle 白色大标题 + 白色卡片网格 + 底部白色菜单条（65/714 比例）。
// 行数按运行时槽位数与列数推导，固定画 4 行会在 columns=8 时画出 32 格而实机
// 只有 16 格（S4）。卡片内保留编号/缩略图占位/日期/预览分区；白卡上的文字
// 不再走元素样式（那是浮动面板时代的深底假设），改用页面语言同一档配色。
void draw_save_preview(ImDrawList* dl, const gal::ui::Theme& theme,
                       const gal::ui::UiElement& element, const gal::ui::UiScreen& screen,
                       const ImVec2& smin, const ImVec2& smax) {
    const float stage_w = smax.x - smin.x;
    const float stage_h = smax.y - smin.y;
    if (stage_w < 8.0f || stage_h < 8.0f) return;
    draw_page_blue_base(dl, smin, smax);
    const gal::game::PageMetrics m = gal::game::page_metrics(stage_w, stage_h);
    draw_page_title(dl, smin, smax, nonempty_or(screen.title, "存档"), true);

    const ImU32 card_border = IM_COL32(168, 190, 214, 200);
    const ImU32 muted = IM_COL32(44, 74, 112, 210);
    const ImU32 accent = IM_COL32(0, 150, 168, 255);
    const ImU32 thumb_bg = IM_COL32(233, 240, 249, 255);
    const ImU32 thumb_empty = IM_COL32(216, 226, 238, 255);
    const float small_font = std::clamp(ImGui::GetFontSize() * 0.78f, 8.0f, 13.0f);

    // 缩小号按钮：仍走 ui_kit，只是给一个字号较小的元素副本（不写进工程数据）。
    gal::ui::UiElement mini = element;
    mini.font_size = std::clamp(ImGui::GetFontSize() * 0.72f, 8.0f, 12.0f);
    mini.style.padding_x = 3.0f;

    const int columns = screen.columns > 0 ? std::clamp(screen.columns, 1, 8) : 4;
    // 与 save_overlay 的 slot_count 对齐：只画 kManualSlotCount 个手动槽，末行可能不满。
    const int rows = static_cast<int>(
        std::ceil(static_cast<float>(gal::game::kManualSlotCount) / static_cast<float>(columns)));
    const float margin = m.pad_x;
    const float grid_w = std::max(0.0f, stage_w - margin * 2.0f);
    const float body_top = smin.y + m.header_h + 8.0f;
    const float body_bottom = smin.y + m.menu_y - 8.0f;
    const float auto_h = std::clamp((body_bottom - body_top) * 0.16f, 30.0f, 56.0f);

    // 自动档示例行：标题用强调色，时间/预览用弱化文字，按钮示意读取动作。
    const char* auto_label =
        item_label_or(find_screen_item(screen, gal::ui::UiAction::AutoLoad), "读取自动档");
    dl->AddText(ImGui::GetFont(), small_font, ImVec2(smin.x + margin + 4.0f, body_top + 2.0f),
                accent, "自动存档");
    dl->AddText(ImGui::GetFont(), small_font,
                ImVec2(smin.x + margin + 4.0f + small_font * 4.4f, body_top + 2.0f), muted,
                kSlotSampleStamp);
    dl->AddText(ImGui::GetFont(), small_font,
                ImVec2(smin.x + margin + 4.0f, body_top + auto_h * 0.55f), muted,
                kSlotSamplePreview);
    const float auto_btn_w = std::clamp(grid_w * 0.22f, 48.0f, 110.0f);
    gal::game::ui_kit::draw_menu_button_visual(
        dl, ImVec2(smin.x + margin + grid_w - auto_btn_w, body_top + auto_h - 26.0f),
        ImVec2(smin.x + margin + grid_w, body_top + auto_h - 4.0f), theme, mini, auto_label,
        nullptr, false, true);

    const float grid_top = body_top + auto_h + 6.0f;
    const float cell_h = (body_bottom - grid_top) / static_cast<float>(rows);
    const float cell_w = grid_w / static_cast<float>(columns);
    const char* buttons[3] = {
        item_label_or(find_screen_item(screen, gal::ui::UiAction::Save), "保存"),
        item_label_or(find_screen_item(screen, gal::ui::UiAction::Load), "读取"),
        item_label_or(find_screen_item(screen, gal::ui::UiAction::Delete), "删除")};
    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < columns; ++col) {
            const int slot = row * columns + col + 1;
            if (slot > gal::game::kManualSlotCount) break; // 末行不满，不画幽灵槽位
            const ImVec2 cmin(smin.x + margin + cell_w * static_cast<float>(col) + 2.0f,
                              grid_top + cell_h * static_cast<float>(row) + 2.0f);
            const ImVec2 cmax(smin.x + margin + cell_w * static_cast<float>(col + 1) - 2.0f,
                              grid_top + cell_h * static_cast<float>(row + 1) - 2.0f);
            if (cmax.x - cmin.x <= 4.0f || cmax.y - cmin.y <= 4.0f) continue;

            dl->PushClipRect(cmin, cmax, true);
            dl->AddRectFilled(cmin, cmax, kWhiteCardColor, 4.0f);
            dl->AddRect(cmin, cmax, card_border, 4.0f);
            // 槽位编号：右上角小字，与页面语言的白卡编号习惯一致。
            char num[8];
            std::snprintf(num, sizeof(num), "%02d", slot);
            dl->AddText(ImGui::GetFont(), small_font,
                        ImVec2(cmax.x - small_font * 2.6f, cmin.y + 3.0f), accent, num);
            const float thumb_w = std::min((cmax.x - cmin.x) * 0.44f, 92.0f);
            const float thumb_h = std::min((cmax.y - cmin.y) * 0.42f, 46.0f);
            const ImVec2 tmin(cmin.x + 4.0f, cmin.y + 4.0f);
            const ImVec2 tmax(tmin.x + thumb_w, tmin.y + thumb_h);
            // 部分槽位画成"空档"，让作者同时看到有档与空档两种状态。
            const ImU32 thumb_fill = (slot % 3 == 0) ? thumb_empty : thumb_bg;
            dl->AddRectFilled(tmin, tmax, thumb_fill, 3.0f);
            dl->AddRect(tmin, tmax, card_border, 3.0f);
            dl->AddText(ImGui::GetFont(), small_font, ImVec2(tmin.x + 3.0f, tmax.y + 3.0f), muted,
                        kSlotSampleStamp);
            dl->AddText(ImGui::GetFont(), small_font,
                        ImVec2(tmin.x + 3.0f, tmax.y + 3.0f + small_font * 1.25f), muted,
                        kSlotSamplePreview);

            const float btn_h = std::clamp((cmax.y - cmin.y) * 0.21f, 11.0f, 20.0f);
            const float btn_y = cmax.y - btn_h - 2.0f;
            const float gap = 3.0f;
            const float btn_w = (cmax.x - cmin.x - 8.0f - gap * 2.0f) / 3.0f;
            for (int b = 0; b < 3; ++b) {
                const float x = cmin.x + 4.0f + (btn_w + gap) * static_cast<float>(b);
                gal::game::ui_kit::draw_menu_button_visual(
                    dl, ImVec2(x, btn_y), ImVec2(x + btn_w, btn_y + btn_h), theme, mini,
                    buttons[b], nullptr, false, b == 0 || slot % 3 != 0);
            }
            dl->PopClipRect();
        }
    }

    // 底部白色菜单条：65/714 比例，7 个图标 + 文字占位（page_menu_bar 的静态示意）。
    dl->AddRectFilled(ImVec2(smin.x, smin.y + m.menu_y), smax, IM_COL32(255, 255, 255, 255));
    const char* menu_labels[gal::game::kPageMenuItemCount] = {"存档", "读档", "设置",
                                                              "记录", "标题", "退出", "返回"};
    const float seg_w = stage_w / static_cast<float>(gal::game::kPageMenuItemCount);
    const float icon_size = std::clamp(m.menu_h * 0.30f, 10.0f, 20.0f);
    const float label_size = std::clamp(m.menu_h * 0.20f, 8.0f, 12.0f);
    const ImU32 bar_col = IM_COL32(26, 62, 96, 220);
    for (int i = 0; i < gal::game::kPageMenuItemCount; ++i) {
        const float cx = smin.x + seg_w * (static_cast<float>(i) + 0.5f);
        gal::game::draw::page_icon(dl, i, ImVec2(cx, smin.y + m.menu_y + m.menu_h * 0.40f),
                                   icon_size, bar_col, 1.5f);
        const float tw = gal::game::draw::text_width(ImGui::GetFont(), label_size, menu_labels[i]);
        gal::game::draw::add_text(
            dl, ImGui::GetFont(), label_size,
            ImVec2(cx - tw * 0.5f, smin.y + m.menu_y + m.menu_h * 0.64f), bar_col,
            menu_labels[i]);
    }
}

// 回看：Bare 半透明压暗 + 白字行，与 game_ui.cpp::draw_backlog_rows 同构：
// 说话人行（小圆播放标记 + 名字）+ 正文行（缩进）+ 行间一条细白横线。
void draw_backlog_preview(ImDrawList* dl, const ImVec2& smin, const ImVec2& smax) {
    const float stage_w = smax.x - smin.x;
    const float stage_h = smax.y - smin.y;
    if (stage_w < 8.0f || stage_h < 8.0f) return;
    dl->AddRectFilled(smin, smax, kPageBareColor);
    struct SampleLine {
        const char* speaker;
        const char* text;
    };
    const SampleLine lines[4] = {{kSampleName, kSampleLineA},
                                 {nullptr, kSampleLineB},
                                 {kSampleName, kSlotSamplePreview},
                                 {nullptr, "（此处按时间顺序显示历史对白）"}};
    // 文字配色照抄 draw_backlog_rows：名字浅青、正文近白、无主行弱化、分隔线 46。
    const ImU32 name_col = IM_COL32(214, 246, 252, 255);
    const ImU32 body_col = IM_COL32(255, 255, 255, 235);
    const ImU32 muted_col = IM_COL32(255, 255, 255, 140);
    const ImU32 separator = IM_COL32(255, 255, 255, 46);
    const float font = std::clamp(stage_h * 0.022f, 9.0f, 16.0f);
    const float x0 = smin.x + stage_w * 0.03f;
    const float x1 = smax.x - stage_w * 0.03f;
    const float top = smin.y + stage_h * 0.08f;
    const float bottom = smin.y + stage_h * 0.92f;
    const float step = std::clamp((bottom - top) / 4.0f, 36.0f, 92.0f);
    const float icon = font * 0.9f;
    for (int i = 0; i < 4; ++i) {
        const float y = top + step * static_cast<float>(i);
        if (y + font * 2.0f > bottom) break; // 舞台极矮时宁少勿叠
        if (lines[i].speaker != nullptr) {
            // 说话人行：小圆播放标记 + 名字（draw_backlog_rows 同款）。
            const ImVec2 center(x0 + icon * 0.5f, y + font * 0.55f);
            dl->AddCircleFilled(center, icon * 0.5f, gal::game::draw::brand_cyan(220), 16);
            dl->AddTriangleFilled(ImVec2(center.x - icon * 0.12f, center.y - icon * 0.22f),
                                  ImVec2(center.x - icon * 0.12f, center.y + icon * 0.22f),
                                  ImVec2(center.x + icon * 0.24f, center.y),
                                  IM_COL32(255, 255, 255, 235));
            gal::game::draw::add_text(dl, ImGui::GetFont(), font,
                                      ImVec2(x0 + icon * 1.55f, y), name_col, lines[i].speaker);
            // 正文缩进在名字下（draw_backlog_rows 的 Indent 同款）。
            gal::game::draw::add_text(dl, ImGui::GetFont(), font,
                                      ImVec2(x0 + icon * 1.55f, y + font * 1.5f), body_col,
                                      lines[i].text);
        } else {
            gal::game::draw::add_text(dl, ImGui::GetFont(), font, ImVec2(x0, y), muted_col,
                                      lines[i].text);
        }
        dl->AddRectFilled(ImVec2(x0, y + step - 4.0f), ImVec2(x1, y + step - 3.0f), separator);
    }
}

// 五个窗口元素的舞台预览：不再画浮动面板（运行时已是全屏页面语言），
// 各预览自己把整个舞台铺成对应页面。元素的 rect 仍供选中框/拖动命中使用，
// 只是页面绘制不再从 rect 取几何。
void draw_window_preview(ImDrawList* dl, const gal::ui::Theme& theme,
                         const gal::ui::UiLayout& layout, const gal::ui::UiElement& element,
                         const ImVec2& stage_min, const ImVec2& stage_max) {
    const gal::ui::UiScreen& screen = screen_for_element(layout, element.id);
    // 页面铺满舞台；裁到舞台内，避免内容盖住编辑器的其它控件。
    dl->PushClipRect(stage_min, stage_max, true);
    if (element.id == gal::ui::ui_ids::kTitleMenu ||
        element.id == gal::ui::ui_ids::kPauseMenu) {
        draw_menu_preview(dl, screen, element.id == gal::ui::ui_ids::kTitleMenu, stage_min,
                          stage_max);
    } else if (element.id == gal::ui::ui_ids::kSettingsWindow) {
        draw_settings_preview(dl, theme, element, screen, stage_min, stage_max);
    } else if (element.id == gal::ui::ui_ids::kSaveWindow) {
        draw_save_preview(dl, theme, element, screen, stage_min, stage_max);
    } else if (element.id == gal::ui::ui_ids::kBacklogWindow) {
        draw_backlog_preview(dl, stage_min, stage_max);
    }
    dl->PopClipRect();
}

// Shift 吸附：0.01 在 1280 宽舞台下约 12.8px，既能对齐又不至于拖起来一格一格跳。
void snap_rect(gal::ui::UiElement& element) {
    const auto quantize = [](float value) { return std::round(value / 0.01f) * 0.01f; };
    element.rect.x = quantize(element.rect.x);
    element.rect.y = quantize(element.rect.y);
    element.rect.w = quantize(element.rect.w);
    element.rect.h = quantize(element.rect.h);
}

} // namespace

UiDesignerPanel::UiDesignerPanel(gal::ir::Project* project) : project_(project) {}

void UiDesignerPanel::cancel_pending_edit() {
    edit_.cancel();
    drag_ = -1;
    drag_resize_ = false;
    drag_locked_ = false;
    selected_ = -1;
    auto_select_done_ = false;
    selected_screen_ = 0;
    mode_ = EditMode::Elements;
    // 工程已被整体替换：旧工程的"未保存"标记不能留给新工程。
    dirty_ = false;
}

void UiDesignerPanel::set_notice(const char* text) {
    notice_ = text;
    notice_until_ = ImGui::GetTime() + 2.0;
}

std::string UiDesignerPanel::element_label(const std::string& id) const {
    if (project_ != nullptr) {
        if (const gal::ui::UiElement* element = project_->ui.find(id)) {
            if (!element->label.empty()) return element->label;
        }
    }
    return id;
}

void UiDesignerPanel::begin_edit(core::UiEditSession::Kind kind, const std::string& element_id,
                                 const std::string& key, const gal::ui::UiLayout* snapshot,
                                 const std::string& display_label) {
    if (project_ == nullptr) return;
    // 拖动类操作在"写入之前"调用，快照直接用当前值；属性面板控件已经改过值，
    // 必须由调用方把本帧起点传进来，否则撤销只能退回"改完之后"。
    const gal::ui::UiLayout& base = snapshot != nullptr ? *snapshot : project_->ui;
    // 屏幕 id 不是元素 id，element_label 只会返回原 id；用屏幕标题做历史名更好认。
    const std::string& name = display_label.empty() ? element_label(element_id) : display_label;
    edit_.begin(kind, element_id, name, key, base);
}

void UiDesignerPanel::commit_edit(core::AppContext& context) {
    if (project_ == nullptr) return;
    if (edit_.commit(project_, context.commands)) dirty_ = true;
}

void UiDesignerPanel::record_change(core::AppContext& context, gal::ui::UiLayout before,
                                    const std::string& label) {
    if (project_ == nullptr) return;
    if (core::dispatch_layout_change(project_, context.commands, std::move(before), label)) {
        dirty_ = true;
    }
}

void UiDesignerPanel::draw(core::AppContext& context) {
    if (project_ == nullptr) {
        ImGui::TextDisabled("未载入工程：界面设计器无法工作");
        return;
    }

    gal::ui::UiLayout& layout = project_->ui;
    // 元素/屏幕缺任一就补齐（见两个 has_all_default_* 的注释）。
    // 这是一次真实的数据修改：不走事务的话"补出来的元素/屏幕"既不能撤销、也不会提示脏，
    // 用户下次保存就把它落盘了（审查 2.4）。
    if (!has_all_default_elements(layout) || !has_all_default_screens(layout)) {
        // ensure_defaults 会把默认元素重排到最前面，selected_ 是下标、会静默指向别的元素。
        // 先按 id 记住选中项，补齐后再按 id 找回来。
        std::string selected_id;
        if (selected_ >= 0 && selected_ < static_cast<int>(layout.elements.size())) {
            selected_id = layout.elements[static_cast<std::size_t>(selected_)].id;
        }
        gal::ui::UiLayout before = layout;
        layout.ensure_defaults();
        record_change(context, std::move(before), "界面：补齐缺失元素与屏幕");
        if (!selected_id.empty()) {
            selected_ = -1;
            for (int i = 0; i < static_cast<int>(layout.elements.size()); ++i) {
                if (layout.elements[static_cast<std::size_t>(i)].id == selected_id) {
                    selected_ = i;
                    break;
                }
            }
        }
    }
    if (selected_ >= static_cast<int>(layout.elements.size())) selected_ = -1;
    if (selected_screen_ < 0 || selected_screen_ >= kScreenCount) selected_screen_ = 0;
    // 首次打开时默认选中第一个元素：否则右栏是空提示，作者得先点一下才知道能改什么。
    // 只做一次——之后点击空白处应能真正取消选中（旧实现每帧把 -1 纠正为 0，永远退不回去）。
    if (!auto_select_done_ && selected_ < 0 && !layout.elements.empty()) {
        selected_ = 0;
        auto_select_done_ = true;
    }

    // 拖动/属性改动在一次交互结束时提交为一条命令，因此 Ctrl+Z 是"回到这次操作之前"，
    // 而不是退一帧。重置类操作同样入历史。
    ImGui::TextDisabled("改动可撤销（Ctrl+Z）· 保存 Ctrl+S · 一次拖动 = 一条历史");
    // 面板无法感知菜单栏的保存动作，只能在保存快捷键按下时清掉本地标记。
    // 已知限制：保存失败（磁盘只读、路径不可写）也会清标记，脏状态无法区分"已保存"与"存了但失败"。
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) dirty_ = false;

    const float footer_h = ImGui::GetTextLineHeightWithSpacing();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float table_h = std::max(160.0f, avail.y - footer_h);

    const ImGuiTableFlags table_flags = ImGuiTableFlags_Resizable |
                                        ImGuiTableFlags_BordersInnerV |
                                        ImGuiTableFlags_SizingStretchProp;
    if (ImGui::BeginTable("##ui_designer_columns", 3, table_flags, ImVec2(0.0f, table_h))) {
        // 属性栏 46%：28% 时下拉框只显示得出 "bg.pane"、"top_lef"，作者看不出完整
        // token 名与锚点值；1600/1100 实测后取审查 P1-9 的建议比例（元素 14 / 预览 40 / 属性 46）。
        ImGui::TableSetupColumn("元素", ImGuiTableColumnFlags_WidthStretch, 0.14f);
        ImGui::TableSetupColumn("预览", ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableSetupColumn("属性", ImGuiTableColumnFlags_WidthStretch, 0.46f);
        ImGui::TableNextRow();

        ImGui::TableNextColumn();
        // UI 套装：整套切换排版与配色（保留作者已编辑的屏幕条目）。放在模式开关之上——
        // 它改的是整份布局，不属于"元素"或"屏幕"任何一侧，两种模式下都要能切。
        {
            const gal::ui::UiPreset* current = gal::ui::find_ui_preset(layout.preset);
            const char* preview = current != nullptr ? current->name : layout.preset.c_str();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("UI 套装");
            // 组合框吃掉剩余宽度：窄栏里也要能点开、看得清套装名。
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##ui_preset", preview)) {
                for (const gal::ui::UiPreset& preset : gal::ui::ui_presets()) {
                    ImGui::PushID(preset.id);
                    const bool is_current = layout.preset == preset.id;
                    if (ImGui::Selectable(preset.name, is_current)) {
                        // 点当前套装不重制：否则会顺手抹掉作者基于该套装的逐项微调。
                        if (!is_current) {
                            // 先给未提交的属性/拖动事务落账，再整体替换，撤销栈顺序才正确。
                            if (edit_.active()) commit_edit(context);
                            gal::ui::UiLayout before = layout;
                            // 切套装只换「元素排版 + 配色」；作者编辑过的屏幕条目
                            // （标题菜单文案、存档列数、设置页开关…）必须原样带走，
                            // 否则一次下拉就把作者的定制全抹了（审查反馈）。
                            const std::vector<gal::ui::UiScreen> author_screens = layout.screens;
                            std::string selected_id;
                            if (selected_ >= 0 &&
                                selected_ < static_cast<int>(layout.elements.size())) {
                                selected_id =
                                    layout.elements[static_cast<std::size_t>(selected_)].id;
                            }
                            layout = gal::ui::merge_preserving_screens(
                                gal::ui::UiLayout::preset_layout(preset.id), author_screens);
                            selected_ = -1;
                            if (!selected_id.empty()) {
                                for (int i = 0; i < static_cast<int>(layout.elements.size()); ++i) {
                                    if (layout.elements[static_cast<std::size_t>(i)].id ==
                                        selected_id) {
                                        selected_ = i;
                                        break;
                                    }
                                }
                            }
                            auto_select_done_ = selected_ >= 0;
                            record_change(context, std::move(before),
                                          "界面：切换到套装「" + std::string(preset.name) + "」");
                            set_notice("已切换套装（Ctrl+Z 可撤销）");
                        }
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (current != nullptr) {
                ImGui::TextDisabled("%s", current->description);
            }
            ImGui::Separator();
        }
        // 左栏顶部切换：元素（几何/样式）、屏幕（窗口条目数据）与滤镜（全屏后处理）。
        {
            int mode_click = static_cast<int>(mode_);
            // 分别取 bool：不能用 || 短路，否则第一个按下时第二个 RadioButton 这一帧根本没画。
            const bool elements_clicked = ImGui::RadioButton("元素", &mode_click, 0);
            const bool screens_clicked = ImGui::RadioButton("屏幕", &mode_click, 1);
            const bool filter_clicked = ImGui::RadioButton("滤镜", &mode_click, 2);
            if (elements_clicked || screens_clicked || filter_clicked) {
                // 切模式前收尾未提交事务：否则屏幕改动会并进元素拖动那一条历史。
                if (edit_.active()) commit_edit(context);
                // 屏幕模式不再继续拖元素：拖动状态一并收干净，防止下一帧接着移动。
                drag_ = -1;
                drag_resize_ = false;
                drag_locked_ = false;
                mode_ = mode_click == 0 ? EditMode::Elements
                                        : mode_click == 1 ? EditMode::Screens
                                                          : EditMode::Filter;
            }
            ImGui::Separator();
        }
        if (mode_ == EditMode::Elements)
            draw_element_list(context);
        else if (mode_ == EditMode::Screens)
            draw_screen_list(context);
        else
            draw_filter_controls(context);

        ImGui::TableNextColumn();
        draw_stage(context);

        ImGui::TableNextColumn();
        if (mode_ == EditMode::Elements)
            draw_properties(context);
        else
            draw_screen_properties(context);

        ImGui::EndTable();
    }

    if (!notice_.empty() && ImGui::GetTime() < notice_until_) {
        ImGui::TextColored(kWarnColor, "%s", notice_.c_str());
    } else {
        ImGui::TextDisabled("左键拖动移动 · 右下角手柄缩放 · 按住 Shift 以 0.01 吸附");
    }
    if (dirty_) {
        ImGui::SameLine();
        ImGui::TextColored(kWarnColor, "● 有未保存改动");
    }
}

void UiDesignerPanel::draw_element_list(core::AppContext& context) {
    gal::ui::UiLayout& layout = project_->ui;

    // 有撤销之后就不再弹确认框：误点一次 Ctrl+Z 就回来了，弹窗只是额外摩擦。
    // 快照必须在 reset 之前取，否则记录到的是"恢复后"的状态。
    const bool reset_all_clicked = ImGui::Button("恢复默认", ImVec2(-FLT_MIN, 0.0f));
    ImGui::SetItemTooltip("恢复全部元素与屏幕的默认布局（Ctrl+Z 可撤销）");
    if (reset_all_clicked) {
        // 先把手头未提交的属性事务落账：否则下面这条 reset 命令会插在它前面，
        // 撤销栈变成「先撤 reset 再撤属性」，状态错位（审查 1.2）。
        if (edit_.active()) commit_edit(context);
        gal::ui::UiLayout before = layout;
        layout.reset_to_default();
        selected_ = layout.elements.empty() ? -1 : 0;
        record_change(context, std::move(before), "界面：恢复默认布局");
        set_notice("已恢复默认布局（Ctrl+Z 可撤销）");
    }
    ImGui::Separator();

    ImGui::BeginChild("##ui_designer_element_list",
                      ImVec2(0.0f, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_None);
    // 对白元素与窗口面板混在一起时很难看出"哪些能拖到标题画面"：
    // 按 is_window_element 分两组，窗口组缩进一级，selected_ 仍是 elements 的真实下标。
    const auto draw_group = [&](const char* heading, bool windows) {
        ImGui::TextDisabled("%s", heading);
        if (windows) ImGui::Indent(10.0f);
        for (int i = 0; i < static_cast<int>(layout.elements.size()); ++i) {
            const gal::ui::UiElement& element = layout.elements[i];
            if (gal::ui::is_window_element(element.id) != windows) continue;
            // 列表只显示中文名：栏宽有限，"对话框  dialogue.box" 会被截成
            // "对话框  dialogo…"，既读不出 id 又更难分辨元素。id 放到 tooltip，
            // 需要跟 JSON 对照时悬停即可。
            std::string text = element.label.empty() ? element.id : element.label;
            if (element.locked) text += "  (锁定)";
            // 预览不再画隐藏元素，列表上必须给出可见标记，否则作者会以为元素丢了。
            if (!element.visible) text += "  (隐藏)";

            ImGui::PushID(i);
            if (ImGui::Selectable(text.c_str(), selected_ == i)) selected_ = i;
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", element.id.c_str());
            ImGui::PopID();
        }
        if (windows) ImGui::Unindent(10.0f);
    };
    draw_group("对白场景", false);
    ImGui::Separator();
    draw_group("窗口面板", true);
    ImGui::EndChild();
}

void UiDesignerPanel::draw_screen_list(core::AppContext& context) {
    gal::ui::UiLayout& layout = project_->ui;
    ImGui::TextDisabled("五个默认屏幕（按 screen.id）");
    ImGui::BeginChild("##ui_designer_screen_list",
                      ImVec2(0.0f, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_None);
    for (int i = 0; i < kScreenCount; ++i) {
        const gal::ui::UiScreen* screen = layout.find_screen(kScreenIds[i]);
        if (screen == nullptr) continue;
        const std::string text = screen->title.empty()
                                     ? screen->id
                                     : screen->title + " · " + screen->id;
        ImGui::PushID(i);
        if (ImGui::Selectable(text.c_str(), selected_screen_ == i)) {
            // 与切模式同理：切换屏幕前先让上一屏的属性编辑单独入历史。
            if (selected_screen_ != i && edit_.active()) commit_edit(context);
            selected_screen_ = i;
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("id: %s\npanel_id: %s\n条目数: %d", screen->id.c_str(),
                              screen->panel_id.c_str(), static_cast<int>(screen->items.size()));
        }
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void UiDesignerPanel::draw_screen_properties(core::AppContext& context) {
    gal::ui::UiLayout& layout = project_->ui;
    if (selected_screen_ < 0 || selected_screen_ >= kScreenCount) {
        ImGui::TextDisabled("在左侧选择一个屏幕");
        return;
    }
    const std::string screen_id = kScreenIds[selected_screen_];
    gal::ui::UiScreen* screen = layout.find_screen(screen_id);
    if (screen == nullptr) {
        ImGui::TextDisabled("屏幕「%s」不存在，请恢复默认布局", screen_id.c_str());
        return;
    }

    // 与元素属性同一套事务：控件直接写数据，帧末按 frame_before 判定是否入历史。
    // 这样一次 Combo / 一次文字输入 / 一次「添加条目」各产生一条，Ctrl+Z 回到操作前。
    gal::ui::UiLayout frame_before = layout;
    // 结构性改动（恢复默认 / 增删 / 排序）前先把上一笔属性事务落账，否则会并成一条历史。
    // commit 会用快照整体替换 layout，screen 引用与本帧起点都必须重新取。
    const auto commit_and_reset = [&]() {
        if (!edit_.active()) return;
        commit_edit(context);
        frame_before = layout;
    };
    const auto refetch_screen = [&]() -> gal::ui::UiScreen* {
        return layout.find_screen(screen_id);
    };
    const std::string history_name =
        screen->title.empty() ? screen_id : screen->title;
    bool changed = false;

    ImGui::BeginChild("##ui_designer_screen_props",
                      ImVec2(0.0f, ImGui::GetContentRegionAvail().y), ImGuiChildFlags_None);
    ImGui::TextUnformatted(history_name.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", screen->id.c_str());
    ImGui::Separator();

    const ImVec4 accent_vect =
        gal::util::theme_to_imvec4(context.theme.color(gal::ui::ThemeColor::AccentPrimary));
    if (ImGui::BeginTable("##ui_designer_screen_table", 2,
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg,
                          ImVec2(0.0f, 0.0f))) {
        ImGui::TableSetupColumn("项", ImGuiTableColumnFlags_WidthStretch, 0.36f);
        ImGui::TableSetupColumn("值", ImGuiTableColumnFlags_WidthStretch, 0.64f);
        const auto section = [&](const char* title) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Spacing();
            ImGui::TextColored(accent_vect, "%s", title);
            ImGui::TableNextColumn();
        };
        const auto row = [&](const char* label) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
        };

        section("屏幕");
        row("标题");
        {
            char buffer[192];
            std::snprintf(buffer, sizeof(buffer), "%s", screen->title.c_str());
            if (ImGui::InputText("##screen_title", buffer, sizeof(buffer))) {
                screen->title = buffer;
                changed = true;
            }
        }
        row("面板元素 id");
        {
            // 只允许绑定到 5 个窗口元素：绑到 dialogue.box 会让窗口预览退化成普通底板。
            const std::string& default_panel =
                gal::ui::UiLayout::default_screen(screen_id).panel_id;
            const bool panel_valid = gal::ui::is_window_element(screen->panel_id);
            // 非法 id 只提示并借默认 id 展示，不静默写入数据。
            const char* preview = panel_valid ? screen->panel_id.c_str()
                                              : (default_panel.empty() ? "（未指定）"
                                                                       : default_panel.c_str());
            if (ImGui::BeginCombo("##screen_panel", preview)) {
                for (int i = 0; i < static_cast<int>(layout.elements.size()); ++i) {
                    const char* id = layout.elements[i].id.c_str();
                    if (!gal::ui::is_window_element(id)) continue;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(id, screen->panel_id == id)) {
                        screen->panel_id = id;
                        changed = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }
            if (!panel_valid) {
                ImGui::TextColored(kWarnColor,
                                   "当前 id「%s」不是窗口元素，预览按「%s」显示；数据未改动。",
                                   screen->panel_id.c_str(), preview);
            }
        }
        if (screen_id == gal::ui::screen_ids::kSave) {
            // columns 只有存档网格用到：写 0 交给运行时/设计器按 4 列兜底。
            row("列数（0=自动）");
            int columns = screen->columns;
            if (ImGui::DragInt("##screen_columns", &columns, 1.0f, 0, 8, "%d",
                               ImGuiSliderFlags_AlwaysClamp)) {
                screen->columns = columns;
                changed = true;
            }
        }

        // 动作下拉：ui_action_name 的全部非空名字（含新增的 auto_load 会自动列出）；
        // （无）用来清空 action，validate() 会提示未设置动作。
        // 不要在这里额外硬编码 "auto_load"：枚举新增后会产生重复项。
        std::vector<const char*> action_names;
        action_names.push_back("（无）");
        for (int a = 1; a <= static_cast<int>(gal::ui::UiAction::Gallery); ++a) {
            const char* name =
                gal::ui::ui_action_name(static_cast<gal::ui::UiAction>(a));
            if (name != nullptr && name[0] != '\0') action_names.push_back(name);
        }

        section(("条目（" + std::to_string(screen->items.size()) + "）").c_str());
        for (int i = 0; i < static_cast<int>(screen->items.size()); ++i) {
            gal::ui::UiScreenItem& item = screen->items[i];
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextColored(accent_vect, "条目 %d", i + 1);
            ImGui::TableNextColumn();

            row("标签");
            {
                char buffer[192];
                std::snprintf(buffer, sizeof(buffer), "%s", item.label.c_str());
                if (ImGui::InputText("##item_label", buffer, sizeof(buffer))) {
                    item.label = buffer;
                    changed = true;
                }
            }
            row("动作");
            {
                const char* preview = item.action.empty() ? "（无）" : item.action.c_str();
                if (ImGui::BeginCombo("##item_action", preview)) {
                    for (int k = 0; k < static_cast<int>(action_names.size()); ++k) {
                        ImGui::PushID(k);
                        const bool selected = (k == 0 && item.action.empty()) ||
                                              (k > 0 && item.action == action_names[k]);
                        if (ImGui::Selectable(action_names[k], selected)) {
                            item.action = k == 0 ? std::string() : std::string(action_names[k]);
                            changed = true;
                        }
                        ImGui::PopID();
                    }
                    ImGui::EndCombo();
                }
            }
            row("提示（hint）");
            {
                char buffer[192];
                std::snprintf(buffer, sizeof(buffer), "%s", item.hint.c_str());
                if (ImGui::InputText("##item_hint", buffer, sizeof(buffer))) {
                    item.hint = buffer;
                    changed = true;
                }
            }
            row("启用");
            changed |= ImGui::Checkbox("##item_enabled", &item.enabled);
            row("类型");
            {
                // 只读展示：运行时 draw_settings_widgets_impl 只按 action 分派，
                // 从不读 item.kind。原先的可编辑下拉会让作者以为改类型能换控件。
                ImGui::TextDisabled("%s（由动作决定，不可修改）",
                                    gal::ui::item_kind_name(item.kind));
            }
            if (is_slider_action(gal::ui::ui_action_from_name(item.action))) {
                // min/max 只对滑杆动作有意义（运行时按 action 取区间）；数据对所有条目都保留，
                // 切回别的动作不会丢区间。始终维持 max>min，避免 clamp() 用默认值覆盖作者输入。
                row("最小值");
                if (ImGui::DragFloat("##item_min", &item.min_value, 0.01f, -10000.0f, 10000.0f,
                                     "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                    changed = true;
                    if (!(item.max_value > item.min_value)) item.max_value = item.min_value + 1.0f;
                }
                row("最大值");
                if (ImGui::DragFloat("##item_max", &item.max_value, 0.01f, -10000.0f, 10000.0f,
                                     "%.3f", ImGuiSliderFlags_AlwaysClamp)) {
                    changed = true;
                    if (!(item.max_value > item.min_value)) item.min_value = item.max_value - 1.0f;
                }
            }
            row("排序 / 删除");
            if (ImGui::Button("上移", ImVec2(0.0f, 0.0f))) {
                commit_and_reset();
                screen = refetch_screen();
                if (screen != nullptr && i > 0 && i < static_cast<int>(screen->items.size())) {
                    std::swap(screen->items[static_cast<std::size_t>(i) - 1],
                              screen->items[static_cast<std::size_t>(i)]);
                    changed = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("下移", ImVec2(0.0f, 0.0f))) {
                commit_and_reset();
                screen = refetch_screen();
                if (screen != nullptr && i + 1 < static_cast<int>(screen->items.size())) {
                    std::swap(screen->items[static_cast<std::size_t>(i)],
                              screen->items[static_cast<std::size_t>(i) + 1]);
                    changed = true;
                }
            }
            ImGui::SameLine();
            if (ImGui::Button("删除条目", ImVec2(0.0f, 0.0f))) {
                commit_and_reset();
                screen = refetch_screen();
                if (screen != nullptr && i < static_cast<int>(screen->items.size())) {
                    screen->items.erase(screen->items.begin() + i);
                    changed = true;
                }
                ImGui::PopID();
                break; // item 引用已失效，本帧不再继续遍历
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }

    ImGui::Spacing();
    if (ImGui::Button("添加条目", ImVec2(-FLT_MIN, 0.0f))) {
        commit_and_reset();
        gal::ui::UiScreen* active = refetch_screen();
        if (active != nullptr) {
            gal::ui::UiScreenItem item;
            item.label = "新条目";
            item.hint.clear();
            item.enabled = true;
            item.kind = gal::ui::UiItemKind::Button;
            item.min_value = 0.0f;
            item.max_value = 1.0f;
            active->items.push_back(std::move(item));
            changed = true;
        }
    }
    if (ImGui::Button("恢复此屏幕默认", ImVec2(-FLT_MIN, 0.0f))) {
        commit_and_reset();
        // 先落账再按 id 重取：commit 可能已整体替换布局，旧 screen 引用不可再用。
        if (refetch_screen() != nullptr) {
            layout.reset_screen(screen_id); // 历史名用 id，避免标题也一起回滚
            changed = true;
        }
    }

    if (changed) {
        layout.clamp(); // 与元素属性一致：先收敛非法值，再让帧末 diff 记录结果
    }
    if (changed && !edit_.active() && layout.to_json() != frame_before.to_json()) {
        begin_edit(core::UiEditSession::Kind::Property, "screen:" + screen_id,
                   "ui:screen:" + screen_id + ":" + std::to_string(++edit_serial_), &frame_before,
                   history_name);
    }
    if (edit_.active() && edit_.kind() == core::UiEditSession::Kind::Property &&
        !ImGui::IsAnyItemActive()) {
        commit_edit(context);
    }

    ImGui::Separator();
    draw_validation();
    ImGui::EndChild();
}

// 「滤镜」模式：全屏后处理（暗角/色偏/背景模糊/景深）可视化调。
// 改动写进面板本地 filter_，再经 filter_set_ 回调写进舞台 → 预览实时反映。
// 滤镜是运行时设置（非工程数据 ui），故不走 UiEditSession/CommandBus 撤销，即调即生效。
void UiDesignerPanel::draw_filter_controls(core::AppContext& context) {
    (void)context;
    ImGui::TextDisabled("全屏后处理滤镜（预览实时生效）");
    ImGui::Separator();

    bool changed = false;
    gal::ui::ScreenFilterSettings f = filter_;

    // ---- 暗角 vignette ----
    if (ImGui::Checkbox("暗角 vignette", &f.vignette_enabled)) changed = true;
    if (f.vignette_enabled) {
        if (ImGui::SliderFloat("暗角强度##vig", &f.vignette_strength, 0.0f, 1.0f, "%.2f"))
            changed = true;
    }

    // ---- 色偏 color grade ----
    if (ImGui::Checkbox("色偏 color grade", &f.grade_enabled)) changed = true;
    if (f.grade_enabled) {
        if (ImGui::Button("暖色")) {
            f.grade_r = 1.18f; f.grade_g = 1.02f; f.grade_b = 0.80f; changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("冷色")) {
            f.grade_r = 0.85f; f.grade_g = 0.95f; f.grade_b = 1.15f; changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("原色")) {
            f.grade_r = 1.0f; f.grade_g = 1.0f; f.grade_b = 1.0f; changed = true;
        }
        if (ImGui::SliderFloat("R##grade", &f.grade_r, 0.5f, 1.5f, "%.2f")) changed = true;
        if (ImGui::SliderFloat("G##grade", &f.grade_g, 0.5f, 1.5f, "%.2f")) changed = true;
        if (ImGui::SliderFloat("B##grade", &f.grade_b, 0.5f, 1.5f, "%.2f")) changed = true;
    }

    // ---- 背景模糊 blur ----
    if (ImGui::Checkbox("背景模糊 blur", &f.blur_enabled)) changed = true;
    if (f.blur_enabled) {
        if (ImGui::SliderInt("半径##blur", &f.blur_radius, 1, 12)) changed = true;
        if (ImGui::SliderFloat("Sigma##blur", &f.blur_sigma, 0.5f, 8.0f, "%.2f"))
            changed = true;
    }

    // ---- 景深 DOF ----
    if (ImGui::Checkbox("景深 DOF", &f.dof_enabled)) changed = true;
    if (f.dof_enabled) {
        if (ImGui::SliderFloat("焦点位置##dof", &f.dof_focus, 0.0f, 1.0f, "%.2f"))
            changed = true;
    }

    if (changed) {
        filter_ = f;
        if (filter_set_) filter_set_(filter_);
    }
    if (ImGui::Button("恢复滤镜默认")) {
        filter_ = gal::ui::ScreenFilterSettings{};
        if (filter_set_) filter_set_(filter_);
    }
    ImGui::TextDisabled("滤镜为运行时设置，即时生效；不进 Ctrl+Z 历史。");

    // ---- 音频（演出可调）：BGM 交叉淡出时长 ----
    // 与滤镜同属"演出可调"主题，故一并放在滤镜模式（不是画面后处理，但都在此面板可视化调）。
    // 拖滑杆即时写进 AudioBus（经 bgm_crossfade_set_ 回调），下一次剧情切 BGM 即用新时长。
    // 拖到 0 = 硬切（无淡入淡出，等价旧的 play 行为）。
    ImGui::Separator();
    ImGui::TextDisabled("音频（预览/实机下一次切 BGM 即生效）");
    if (ImGui::SliderFloat("BGM 交叉淡出时长(ms)##bgmxf", &bgm_crossfade_ms_,
                           0.0f, 5000.0f, "%.0f")) {
        if (bgm_crossfade_set_) bgm_crossfade_set_(bgm_crossfade_ms_);
    }
    ImGui::SameLine();
    ImGui::TextDisabled(bgm_crossfade_ms_ <= 0.0f ? "(硬切)" : "(淡入淡出)");
    if (ImGui::Button("恢复 BGM 时长默认")) {
        bgm_crossfade_ms_ = gal::game::kDefaultBgmCrossfadeMs;
        if (bgm_crossfade_set_) bgm_crossfade_set_(bgm_crossfade_ms_);
    }
    ImGui::TextDisabled("BGM 时长为运行时设置，即时生效；不进 Ctrl+Z 历史。");
}

void UiDesignerPanel::draw_stage(core::AppContext& context) {
    gal::ui::UiLayout& layout = project_->ui;

    // 属性控件已经失焦但事务还没提交（例如用鼠标点画布把焦点挪走了）：
    // 先收尾，否则接下来的拖动会被并进「上一次改属性」那一条，撤销时一起回滚。
    if (edit_.active() && edit_.kind() == core::UiEditSession::Kind::Property &&
        !ImGui::IsAnyItemActive()) {
        commit_edit(context);
    }
    // 屏幕模式右栏显示的是屏幕属性，看不到元素属性面板：舞台只保留预览，
    // 禁用命中/拖动/选框，避免作者拖了元素却感觉"改了没地方看"。
    const bool interactive = mode_ == EditMode::Elements;
    if (!interactive) {
        drag_ = -1;
        drag_resize_ = false;
        drag_locked_ = false;
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    if (avail.x < 64.0f || avail.y < 64.0f) {
        ImGui::TextDisabled("面板空间不足，无法绘制舞台预览");
        return;
    }

    // 可用区域内居中一块 16:9 舞台
    const float stage_w = std::min(avail.x - 8.0f, (avail.y - 8.0f) * kStageAspect);
    const float stage_h = stage_w / kStageAspect;
    const ImVec2 area_min = ImGui::GetCursorScreenPos();
    const ImVec2 stage_min(area_min.x + (avail.x - stage_w) * 0.5f,
                           area_min.y + (avail.y - stage_h) * 0.5f);
    const ImVec2 stage_max(stage_min.x + stage_w, stage_min.y + stage_h);

    // 用整块可用区域当输入面：舞台外的点击也能取消选中、结束拖拽。
    ImGui::InvisibleButton("##ui_designer_stage", avail);
    const bool hovered = ImGui::IsItemHovered();
    ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const gal::ui::Theme& theme = context.theme;
    const ImU32 accent = to_imgui_color(theme.color(gal::ui::ThemeColor::AccentPrimary));
    const ImU32 stage_bg = to_imgui_color(theme.color(gal::ui::ThemeColor::BgApp));
    const ImU32 stage_border = to_imgui_color(theme.color(gal::ui::ThemeColor::BorderStrong));
    const ImU32 hint_color = to_imgui_color(theme.color(gal::ui::ThemeColor::TextTertiary));

    dl->AddRectFilled(stage_min, stage_max, stage_bg);
    dl->AddRect(stage_min, stage_max, stage_border, 0.0f, 0, 1.0f);
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                ImVec2(stage_min.x + 8.0f, stage_min.y + 6.0f), hint_color, "16:9 舞台预览");

    const auto color_of = [&](const gal::ui::UiElement& element, int token, std::uint32_t rgba,
                              float alpha) {
        return to_imgui_color(
            gal::ui::resolve_color(&theme, token, rgba, alpha, element.style.opacity));
    };

    const int count = static_cast<int>(layout.elements.size());

    // 五个窗口元素都是全屏页面。同时铺上去只会互相盖住（矢量表末尾的回看页会糊住整个
    // 舞台，对话框预览彻底看不见），命中也会被最上层窗口抢走。只画"当前正在编辑的那一页"：
    // 元素模式取选中的窗口元素；屏幕模式取当前屏幕绑定的窗口，编辑条目时能直接看到该页。
    std::string preview_window_id;
    if (mode_ == EditMode::Elements) {
        if (selected_ >= 0 && selected_ < count &&
            gal::ui::is_window_element(layout.elements[static_cast<std::size_t>(selected_)].id)) {
            preview_window_id = layout.elements[static_cast<std::size_t>(selected_)].id;
        }
    } else if (selected_screen_ >= 0 && selected_screen_ < kScreenCount) {
        if (const gal::ui::UiScreen* screen = layout.find_screen(kScreenIds[selected_screen_])) {
            preview_window_id = gal::ui::is_window_element(screen->panel_id)
                                    ? screen->panel_id
                                    : default_window_id_for_screen(kScreenIds[selected_screen_]);
        }
    }

    for (int i = 0; i < count; ++i) {
        const gal::ui::UiElement& element = layout.elements[i];
        // visible=false 的元素运行时不画：预览同样不画，也不能被点中拖走
        // （否则作者把元素藏起来后，画布上还浮着一个拖得动的"幽灵"）。
        if (!element.visible) continue;
        // 五个窗口面板走独立分支：预览按全屏页面语言铺满整个舞台（运行时同一观感），
        // 不能落进下面的通用 AddRectFilled，否则窗口会被当成对白底板重画一层。
        // 元素的 rect 仍照常参与选中框/拖动/缩放，只是不再决定页面绘制的几何。
        if (gal::ui::is_window_element(element.id)) {
            // 只有当前编辑的那一页铺页面；其余窗口只保留选框/命中区域，避免五层叠画。
            if (element.id == preview_window_id) {
                draw_window_preview(dl, theme, layout, element, stage_min, stage_max);
            }
            continue;
        }
        const gal::ui::PixelRect pr = visual_rect(element, stage_w, stage_h);
        const ImVec2 mn(stage_min.x + pr.x, stage_min.y + pr.y);
        const ImVec2 mx(mn.x + std::max(pr.w, 1.0f), mn.y + std::max(pr.h, 1.0f));
        const float box_w = mx.x - mn.x;
        const float box_h = mx.y - mn.y;
        const float font_size = preview_font_size(element, stage_h);
        const float pad_x = gal::ui::scale_px(element.style.padding_x, stage_h);
        const float pad_y = gal::ui::scale_px(element.style.padding_y, stage_h);
        const float radius = std::clamp(gal::ui::scale_px(element.style.radius_px, stage_h), 0.0f,
                                        box_h * 0.5f);
        const float border_w = std::max(gal::ui::scale_px(element.style.border_width, stage_h), 0.0f);
        const ImU32 fill = color_of(element, element.style.fill_token, element.style.fill_rgba,
                                    element.style.fill_alpha);
        const ImU32 border = color_of(element, element.style.border_token, element.style.border_rgba,
                                      element.style.border_alpha);
        const ImU32 text = color_of(element, element.style.text_token, element.style.text_rgba,
                                    element.style.text_alpha);
        // 文字描边/阴影预览：与 runtime_stage 同一套换算（720p 基准像素 -> 舞台像素）。
        // 预览走同一份 add_text_fx，保证"设计器看到的描边粗细/阴影偏移 == 实机"。
        const auto text_fx_of = [&]() {
            gal::game::draw::TextFx fx;
            fx.outline_px = gal::ui::scale_px(element.style.text_outline_px, stage_h);
            fx.shadow_px = gal::ui::scale_px(element.style.text_shadow_px, stage_h);
            fx.shadow_rgba = element.style.text_shadow_rgba;
            return fx;
        };

        if (element.id == gal::ui::ui_ids::kChoiceList) {
            // 选项组容器本身不画底/边（运行时也只画按钮），只靠三个示意按钮体现字号与间距。
            const bool has_hover = element.style.hover_token >= 0 ||
                                   (element.style.hover_rgba & 0xFFu) != 0u;
            for (int item = 0; item < kChoicePreviewCount; ++item) {
                const gal::ui::PixelRect ir = gal::ui::choice_item_rect(
                    element, stage_w, stage_h, item, kChoicePreviewCount);
                const ImVec2 imn(stage_min.x + ir.x, stage_min.y + ir.y);
                const ImVec2 imx(imn.x + std::max(ir.w, 1.0f), imn.y + std::max(ir.h, 1.0f));
                const bool hot = hovered && io.MousePos.x >= imn.x && io.MousePos.x <= imx.x &&
                                 io.MousePos.y >= imn.y && io.MousePos.y <= imx.y;
                const ImU32 item_fill =
                    (hot && has_hover)
                        ? to_imgui_color(gal::ui::resolve_color(&theme, element.style.hover_token,
                                                               element.style.hover_rgba, 1.0f,
                                                               element.style.opacity))
                        : fill;
                const float item_radius = std::clamp(
                    gal::ui::scale_px(element.style.radius_px, stage_h), 0.0f, (imx.y - imn.y) * 0.5f);
                dl->AddRectFilled(imn, imx, item_fill, item_radius);
                if (border_w > 0.0f) dl->AddRect(imn, imx, border, item_radius, 0, border_w);

                // 「序号 + 文本」作为一个整体按 text_align 摆放，与 runtime_stage.cpp 的
                // group_w / prefix_x 同一套逻辑：Center 时序号贴左、文本居中；Left 从左边距起；
                // Right 整体贴右。少了这段，设计器看起来居中、实机却是贴左。
                const std::string prefix = std::to_string(item + 1) + ". ";
                const ImVec2 prefix_ts = ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f,
                                                                        prefix.c_str());
                const ImVec2 label_ts = ImGui::GetFont()->CalcTextSizeA(
                    font_size, FLT_MAX, 0.0f, kChoiceLabels[item]);
                const float group_w = prefix_ts.x + label_ts.x;
                float prefix_x = imn.x + pad_x;
                if (element.text_align == gal::ui::UiTextAlign::Right) {
                    prefix_x = imx.x - pad_x - group_w;
                }
                const float text_y = imn.y + ((imx.y - imn.y) - font_size) * 0.5f;
                const float label_x =
                    element.text_align == gal::ui::UiTextAlign::Center
                        ? std::max(prefix_x + prefix_ts.x + pad_x,
                                   imn.x + ((imx.x - imn.x) - label_ts.x) * 0.5f)
                        : prefix_x + prefix_ts.x;
                const ImVec4 clip(imn.x, imn.y, imx.x, imx.y);
                dl->AddText(ImGui::GetFont(), font_size, ImVec2(prefix_x, text_y), text,
                            prefix.c_str(), nullptr, 0.0f, &clip);
                dl->AddText(ImGui::GetFont(), font_size, ImVec2(label_x, text_y), text,
                            kChoiceLabels[item], nullptr, 0.0f, &clip);
            }
            continue;
        }

        dl->AddRectFilled(mn, mx, fill, radius);

        // 九宫格贴图底板预览：与 runtime_stage.cpp 共用 nine_slice_rects，切法完全一致
        // （WYSIWYG）。运行时目前只对白底板（dialogue.box）启用贴图，这里保持同一条件，
        // 避免"预览画了贴图、实机没有"。纹理走与舞台预览同一份 texture_lookup_ 管线。
        // 与实机一致：贴图不受填充透明度限制（作者填了 image 就要看到），描边压在贴图之上。
        if (element.id == gal::ui::ui_ids::kDialogueBox && texture_lookup_ != nullptr &&
            !element.style.image.empty()) {
            const game::StageTexture tex = texture_lookup_(element.style.image);
            if (tex.valid() && tex.width > 0 && tex.height > 0) {
                const ImTextureID tex_id = static_cast<ImTextureID>(tex.gl_texture);
                const gal::ui::PixelRect box_px{mn.x, mn.y, box_w, box_h};
                gal::ui::NineSliceCell cells[gal::ui::kNineSliceCells];
                gal::ui::nine_slice_rects(box_px, static_cast<float>(tex.width),
                                          static_cast<float>(tex.height),
                                          element.style.slice_l, element.style.slice_r,
                                          element.style.slice_t, element.style.slice_b, stage_h,
                                          nullptr, cells);
                const int img_alpha = static_cast<int>(
                    std::clamp(element.style.image_alpha, 0.0f, 1.0f) * 255.0f + 0.5f);
                const ImU32 tint = IM_COL32(255, 255, 255, img_alpha);
                const float tw = static_cast<float>(tex.width);
                const float th = static_cast<float>(tex.height);
                for (const gal::ui::NineSliceCell& cell : cells) {
                    if (cell.dest.w <= 0.0f || cell.dest.h <= 0.0f) continue;
                    // TextureManager 已做 Y 翻转：源顶部对应 v=1，故 v = 1 - y/h。
                    const ImVec2 uv0(cell.src.x / tw, 1.0f - cell.src.y / th);
                    const ImVec2 uv1((cell.src.x + cell.src.w) / tw,
                                     1.0f - (cell.src.y + cell.src.h) / th);
                    dl->AddImage(tex_id, ImVec2(cell.dest.x, cell.dest.y),
                                 ImVec2(cell.dest.x + cell.dest.w, cell.dest.y + cell.dest.h),
                                 uv0, uv1, tint);
                }
            }
        }

        // 描边压在纯色底板/贴图之上（与 runtime_stage.cpp 同一层次）。
        if (border_w > 0.0f) dl->AddRect(mn, mx, border, radius, 0, border_w);

        if (element.id == gal::ui::ui_ids::kDialogueText) {
            // 两行示例对白：逐行按 text_align 算起点，作者靠它判断字号与行距。
            // aligned_text_x 内部自己减 padding，所以传整框宽（传内缩后的宽度会再缩一次，居中/右对齐会偏）。
            const float line_step = font_size * std::max(element.line_spacing, 1.0f);
            const char* const samples[2] = {kSampleLineA, kSampleLineB};
            const gal::game::draw::TextFx preview_fx = text_fx_of();
            for (int line = 0; line < 2; ++line) {
                const float line_w = ImGui::GetFont()
                                         ->CalcTextSizeA(font_size, FLT_MAX, 0.0f, samples[line])
                                         .x;
                const float x =
                    gal::ui::aligned_text_x(element.text_align, mn.x, box_w, line_w, pad_x);
                const ImVec2 pos(x, mn.y + pad_y + line_step * static_cast<float>(line));
                // 作者配了描边/阴影时走 add_text_fx 预览特效；默认保持原有裁剪 AddText。
                if (preview_fx.has_effect()) {
                    gal::game::draw::add_text_fx(dl, ImGui::GetFont(), font_size, pos, text,
                                                 samples[line], preview_fx);
                } else {
                    const ImVec4 clip(mn.x, mn.y, mx.x, mx.y);
                    dl->AddText(ImGui::GetFont(), font_size, pos, text, samples[line], nullptr,
                                0.0f, &clip);
                }
            }
        } else if (element.id == gal::ui::ui_ids::kNameBox) {
            // 姓名框：对齐与 padding_y 与 runtime_stage.cpp 完全同源——
            // pad_y > 0 时文字顶到内边距，否则在框内垂直居中（否则作者调了上边距实机没反应）。
            const float sample_w = ImGui::GetFont()
                                       ->CalcTextSizeA(font_size, FLT_MAX, 0.0f, kSampleName)
                                       .x;
            const float x =
                gal::ui::aligned_text_x(element.text_align, mn.x, box_w, sample_w, pad_x);
            const float y = pad_y > 0.0f ? mn.y + pad_y : mn.y + (box_h - font_size) * 0.5f;
            const gal::game::draw::TextFx name_fx = text_fx_of();
            if (name_fx.has_effect()) {
                gal::game::draw::add_text_fx(dl, ImGui::GetFont(), font_size, ImVec2(x, y), text,
                                             kSampleName, name_fx);
            } else {
                const ImVec4 clip(mn.x, mn.y, mx.x, mx.y);
                dl->AddText(ImGui::GetFont(), font_size, ImVec2(x, y), text, kSampleName, nullptr,
                            0.0f, &clip);
            }
        } else if (element.id == gal::ui::ui_ids::kAdvanceHint) {
            // 与 runtime_stage 共用 advance_tip_size：原先前端按 min(w,h)*0.35 画，
            // 实机按 h 画，两边差 4 倍且 W 在实机无效（审查 2-3）。
            const float cx = (mn.x + mx.x) * 0.5f;
            const float cy = (mn.y + mx.y) * 0.5f;
            const float size = gal::ui::advance_tip_size(element, stage_w, stage_h);
            dl->AddCircleFilled(ImVec2(cx, cy), size * 0.95f, IM_COL32(0, 0, 0, 46), 24);
            dl->AddTriangleFilled(ImVec2(cx - size, cy - size * 0.6f),
                                  ImVec2(cx + size, cy - size * 0.6f),
                                  ImVec2(cx, cy + size * 0.8f), text);
        } else if (element.id == gal::ui::ui_ids::kHudQuickbar) {
            // 功能栏：项数 / 文案 / 动作全部来自 layout.hud_buttons（作者可配置），
            // 与 runtime_stage.cpp 共用 hud_button_count / hud_button_action /
            // hud_button_label 这一份实现，数据改了预览自动跟上。
            // 排布对齐 runtime_stage.cpp 的扁平分支：图标带上、标签贴底留 2px，
            // 字号直接取元素字号（bar_font），旧的 ×0.62 会让预览比实机偏小。
            // 与运行时一致：预览也跳过「返回」（运行时 hud_button_runtime_hidden
            // 会隐藏它），其余按钮重新等分——否则预览 12 格、实机 11 格，位置错位。
            const int bar_count = gal::ui::hud_button_count(layout);
            // draw_indices 容量取固定上限（按钮数由数据决定，内置默认 12 项，64 富余）；
            // 不能用 hud_button_count() 做数组长度——它是运行时函数，不是编译期常量。
            int draw_indices[64];
            int draw_count = 0;
            for (int b = 0; b < bar_count; ++b) {
                if (gal::ui::hud_button_runtime_hidden(gal::ui::hud_button_action(layout, b)))
                    continue;
                draw_indices[draw_count++] = b;
            }
            for (int di = 0; di < draw_count; ++di) {
                const int b = draw_indices[di];
                const gal::ui::PixelRect item =
                    gal::ui::hud_button_rect(element, stage_w, stage_h, di, draw_count);
                if (item.w <= 0.0f || item.h <= 0.0f) continue;
                const ImVec2 bmn(stage_min.x + item.x, stage_min.y + item.y);
                const ImVec2 bmx(bmn.x + item.w, bmn.y + item.h);
                // 占位（None）按钮按禁用观感画（返回已被整体跳过，不进预览）。
                // 按动作判断而不是按下标，作者改顺序后仍正确。
                const bool disabled =
                    gal::ui::hud_button_action(layout, b) == gal::ui::HudButtonAction::None;
                const char* label = gal::ui::hud_button_label(layout, b);
                const ImU32 item_text = disabled ? scaled_rgb(text, 0.45f) : text;
                // 预览不参与 hover：运行时未注入回调时同样不画悬停底色、不设手型光标。
                draw_icon_placeholder(
                    dl, ImVec2((bmn.x + bmx.x) * 0.5f, bmn.y + item.h * 0.38f), item.h, item_text);
                const float tw =
                    ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, label).x;
                // 预览舞台窄时单个按钮放不下完整标签：只画图标（文字会被 clip 成
                // 半截、按钮之间互相重叠，比不画更糟）。运行时全屏按钮足够宽，不受影响。
                if (tw + 4.0f <= item.w) {
                    const ImVec4 clip(bmn.x, bmn.y, bmx.x, bmx.y);
                    dl->AddText(ImGui::GetFont(), font_size,
                                ImVec2((bmn.x + bmx.x - tw) * 0.5f,
                                       bmx.y - font_size - gal::ui::scale_px(2.0f, stage_h)),
                                item_text, label, nullptr, 0.0f, &clip);
                }
            }
        } else if (element.id == gal::ui::ui_ids::kHudRail) {
            // 右侧竖排快捷列：几何来自 rail_button_rect（纵向等分、x/w 为元素全宽），
            // 文字按 text_align 右对齐；图标在文字左侧 6px 处用细线方框占位。
            // 与功能栏同构：无底板（填充 alpha=0 时不画）、白色细字、不参与 hover。
            const int rail_count = gal::ui::rail_button_count();
            const float icon_gap = gal::ui::scale_px(6.0f, stage_h);
            for (int b = 0; b < rail_count; ++b) {
                const gal::ui::PixelRect item =
                    gal::ui::rail_button_rect(element, stage_w, stage_h, b, rail_count);
                if (item.w <= 0.0f || item.h <= 0.0f) continue;
                const ImVec2 bmn(stage_min.x + item.x, stage_min.y + item.y);
                const ImVec2 bmx(bmn.x + item.w, bmn.y + item.h);
                const char* label = gal::ui::rail_button_label(b);
                const float tw =
                    ImGui::GetFont()->CalcTextSizeA(font_size, FLT_MAX, 0.0f, label).x;
                const float text_x =
                    gal::ui::aligned_text_x(element.text_align, bmn.x, item.w, tw, pad_x);
                const ImVec4 clip(bmn.x, bmn.y, bmx.x, bmx.y);
                dl->AddText(ImGui::GetFont(), font_size,
                            ImVec2(text_x, bmn.y + (item.h - font_size) * 0.5f), text, label,
                            nullptr, 0.0f, &clip);
                const float icon_half = icon_placeholder_half(item.h);
                draw_icon_placeholder(dl,
                                      ImVec2(text_x - icon_gap - icon_half,
                                             (bmn.y + bmx.y) * 0.5f),
                                      item.h, text);
            }
        }
    }

    // 底部操作提示不再假设固定屏幕位置：从选项组并集的底边 +6px 推出来，
    // 作者把选项组挪走时提示跟着走（运行时同样画在选项组下方）。
    if (const gal::ui::UiElement* choices = layout.find(gal::ui::ui_ids::kChoiceList)) {
        if (choices->visible) {
            const gal::ui::PixelRect choice_rect = visual_rect(*choices, stage_w, stage_h);
            const float hint_size =
                std::max(gal::ui::auto_font_size(gal::ui::ui_ids::kAdvanceHint, stage_h), 10.0f);
            const ImVec2 hint_ts =
                ImGui::GetFont()->CalcTextSizeA(hint_size, FLT_MAX, 0.0f, kChoiceHintText);
            const ImVec4 clip(stage_min.x, stage_min.y, stage_max.x, stage_max.y);
            dl->AddText(ImGui::GetFont(), hint_size,
                        ImVec2(stage_min.x + stage_w * 0.5f - hint_ts.x * 0.5f,
                               stage_min.y + choice_rect.bottom() + kChoiceHintGapPx),
                        hint_color, kChoiceHintText, nullptr, 0.0f, &clip);
        }
    }

    // 选中框与手柄最后画，盖在任何元素之上；矩形来源与命中判定完全相同（visual_rect）。
    const auto draw_selection = [&](const gal::ui::UiElement& element) {
        const gal::ui::PixelRect pr = visual_rect(element, stage_w, stage_h);
        const ImVec2 mn(stage_min.x + pr.x, stage_min.y + pr.y);
        const ImVec2 mx(mn.x + std::max(pr.w, 1.0f), mn.y + std::max(pr.h, 1.0f));
        dl->AddRect(ImVec2(mn.x - 1.0f, mn.y - 1.0f), ImVec2(mx.x + 1.0f, mx.y + 1.0f), accent,
                    0.0f, 0, 2.0f);
        const ImVec2 corners[4] = {mn, ImVec2(mx.x, mn.y), mx, ImVec2(mn.x, mx.y)};
        for (const ImVec2& corner : corners) {
            dl->AddRectFilled(ImVec2(corner.x - kHandleHalf, corner.y - kHandleHalf),
                              ImVec2(corner.x + kHandleHalf, corner.y + kHandleHalf), accent);
        }
    };
    if (interactive && selected_ >= 0 && selected_ < count &&
        layout.elements[static_cast<std::size_t>(selected_)].visible)
        draw_selection(layout.elements[static_cast<std::size_t>(selected_)]);

    const auto point_in = [](const gal::ui::PixelRect& rect, float lx, float ly) {
        return lx >= rect.x && lx <= rect.x + rect.w && ly >= rect.y && ly <= rect.y + rect.h;
    };
    const auto inside_stage = [&](float sx, float sy) {
        return sx >= stage_min.x && sx <= stage_max.x && sy >= stage_min.y && sy <= stage_max.y;
    };
    // 右下角手柄命中（与画出来的手柄同源）。选项组取并集的右下角，不再是容器底边。
    const auto on_resize_handle = [&](const gal::ui::PixelRect& rect, float lx, float ly) {
        return std::fabs(lx - rect.right()) <= kResizeGrabPx &&
               std::fabs(ly - rect.bottom()) <= kResizeGrabPx;
    };

    if (interactive && hovered && drag_ < 0 && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        int hit = -1;
        // 选中项是否为「窗口面板」元素：窗口是全屏页，选中后整个舞台都是这一页的视觉。
        const bool selected_is_window = selected_ >= 0 && selected_ < count &&
            gal::ui::is_window_element(layout.elements[static_cast<std::size_t>(selected_)].id);
        if (inside_stage(io.MousePos.x, io.MousePos.y)) {
            const float lx = io.MousePos.x - stage_min.x;
            const float ly = io.MousePos.y - stage_min.y;
            // 已选中元素优先：五个窗口元素的矩形互相重叠，若不优先，
            // 点在重叠区总会被矢量表末尾的窗口抢走，选中项无缘无故跳走。
            if (selected_ >= 0 && selected_ < count &&
                layout.elements[static_cast<std::size_t>(selected_)].visible &&
                point_in(visual_rect(layout.elements[static_cast<std::size_t>(selected_)],
                                     stage_w, stage_h),
                          lx, ly)) {
                hit = selected_;
            }
            // 已选中窗口页：点框外也保持当前窗口。窗口是全屏页，整个舞台都是这一页的视觉，
            // 不应被「看不见的其他窗口」的全屏矩形抢走而莫名其妙切换到别的窗口面板。
            // 换窗口走左栏列表点击。
            if (selected_is_window) hit = selected_;
            // 后画的元素在上层，命中测试从后往前。窗口元素排在默认元素表末尾且面积大，
            // 从后往前才能让它们抢在对白底板前面被选中；改成顺序遍历会永远点不中窗口。
            // visual_rect 对窗口已改走 element_visual_rect -> resolve_window_rect，
            // 选框、命中、拖动基准三处用的是同一个矩形。隐藏元素不参与命中。
            for (int i = count - 1; i >= 0 && hit < 0; --i) {
                if (!layout.elements[static_cast<std::size_t>(i)].visible) continue;
                if (point_in(visual_rect(layout.elements[static_cast<std::size_t>(i)], stage_w,
                                         stage_h),
                              lx, ly)) {
                    hit = i;
                    break;
                }
            }
        }
        selected_ = hit;
        if (hit >= 0 && !selected_is_window) {
            const gal::ui::UiElement& element = layout.elements[hit];
            const gal::ui::PixelRect pr = visual_rect(element, stage_w, stage_h);
            const float lx = io.MousePos.x - stage_min.x;
            const float ly = io.MousePos.y - stage_min.y;
            drag_ = hit;
            drag_press_x_ = io.MousePos.x;
            drag_press_y_ = io.MousePos.y;
            // 起点必须是"并集矩形"：拖动全程以它为基准做位移，避免逐帧累加漂移。
            drag_start_ = pr;
            drag_locked_ = element.locked;
            drag_resize_ = on_resize_handle(pr, lx, ly);
            // 事务起点：必须在任何位移写入之前快照，否则 Ctrl+Z 只能退回"上一帧"。
            // 锁定元素也开事务——没有实际变化时 commit 会丢弃空事务。
            begin_edit(drag_resize_ ? core::UiEditSession::Kind::Resize
                                    : core::UiEditSession::Kind::Move,
                       element.id,
                       // 加序号：同一次拖动在同一个事务里，天然只有一条命令；
                       // 不带序号的话"连拖两次"会被 CommandBus 按同 key 合并，
                       // 一次 Ctrl+Z 直接从第二次落点跳回第一次之前（审查 1.1）。
                       std::string("ui:") + (drag_resize_ ? "resize:" : "move:") + element.id +
                           ":" + std::to_string(++edit_serial_));
        }
    }

    if (interactive && drag_ >= 0) {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // 松手才算一次操作：中途每帧的变化都留在同一个事务里。
            commit_edit(context);
            drag_ = -1;
            drag_resize_ = false;
            drag_locked_ = false;
        } else if (drag_ >= count) {
            // 元素在拖动过程中被删掉：事务必须一起丢，否则它会永远 active，
            // 之后所有 begin 都被 no-op 吞掉，面板再也产生不了撤销记录（审查 2.2）。
            edit_.cancel();
            drag_ = -1;
        } else {
            gal::ui::UiElement& element = layout.elements[drag_];
            const float dx = io.MousePos.x - drag_press_x_;
            const float dy = io.MousePos.y - drag_press_y_;
            if (drag_locked_) {
                if (std::fabs(dx) > 1.0f || std::fabs(dy) > 1.0f) {
                    // 明确"缩放也被禁"：锁定是完整保护（移动 + 缩放都算改几何），
                    // 只说"无法拖动"会让作者以为还能拉右下角手柄。
                    set_notice("该元素已锁定，无法拖动或缩放（在右侧取消「锁定」后再试）");
                }
            } else if (drag_resize_) {
                resize_element(element, drag_start_, dx, dy, stage_w, stage_h);
                sanitize_element(element);
                // 只夹被拖元素：拖动中其余元素/屏幕不会变脏，全量 layout.clamp() 是每帧的
                // 无谓 O(n) 开销（审查 #8）。收尾 commit 前仍会过一遍全量 clamp。
                clamp_element_geometry(element);
                if (io.KeyShift) snap_rect(element);
                // 不在这里置脏：按下再松开、鼠标没动也算"没改"，
                // 由 commit 是否真的提交过来决定（审查 2.5）。
            } else {
                // 位移作用在并集矩形上：BottomCenter 的 rect.y 是底边，若直接把并集左上角写进
                // rect.y，整组会往上跳一个框高（R1）。set_visual_origin 负责把它反解回 rect.x/y，
                // 效果是"并集移动量 == 鼠标位移"（dy=+10 时三个按钮整体下移 10px）。
                set_visual_origin(element, drag_start_.x + dx, drag_start_.y + dy, stage_w,
                                  stage_h);
                sanitize_element(element);
                clamp_element_geometry(element);
                if (io.KeyShift) snap_rect(element);
                // 同上：脏标记交给 commit 的返回值，避免空拖动留下"有未保存改动"。
            }
        }
    }

    // 鼠标形状反馈：右下角手柄提示可缩放，元素内部提示可拖动。
    if (interactive && hovered && drag_ < 0 && inside_stage(io.MousePos.x, io.MousePos.y)) {
        const float lx = io.MousePos.x - stage_min.x;
        const float ly = io.MousePos.y - stage_min.y;
        for (int i = count - 1; i >= 0; --i) {
            const gal::ui::UiElement& element = layout.elements[static_cast<std::size_t>(i)];
            if (!element.visible) continue;
            const gal::ui::PixelRect pr = visual_rect(element, stage_w, stage_h);
            if (!point_in(pr, lx, ly)) continue;
            const bool on_handle = on_resize_handle(pr, lx, ly);
            if (element.locked) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Arrow);
            } else {
                ImGui::SetMouseCursor(on_handle ? ImGuiMouseCursor_ResizeNWSE
                                                : ImGuiMouseCursor_Hand);
            }
            break;
        }
    }
}

void UiDesignerPanel::draw_properties(core::AppContext& context) {
    gal::ui::UiLayout& layout = project_->ui;
    if (selected_ < 0 || selected_ >= static_cast<int>(layout.elements.size())) {
        ImGui::TextDisabled("在左侧选择一个元素");
        ImGui::Spacing();
        ImGui::TextWrapped("选中元素后可以调整它的位置、锚点、字号与配色；改动会直接写进工程数据。");
        return;
    }

    gal::ui::UiElement& element = layout.elements[selected_];
    // 先固定 id：commit_edit / record_change 会把整个 UiLayout 赋值回 project_->ui，
    // vector 内容被替换后 element 引用立即悬空。后面只允许用 selected_id，不许再碰 element。
    const std::string selected_id = element.id;
    const gal::ui::Theme& theme = context.theme;
    const bool is_choice_list = element.id == gal::ui::ui_ids::kChoiceList;
    const bool is_window = gal::ui::is_window_element(element.id);

    bool changed = false;
    // 控件是直接写 element 引用的，这里留一份本帧起点：收尾时据此判断
    // "这一帧到底改了什么"，并作为撤销的起点（必须早于任何控件绘制）。
    const gal::ui::UiLayout frame_before = layout;
    ImGui::BeginChild("##ui_designer_props", ImVec2(0.0f, ImGui::GetContentRegionAvail().y),
                      ImGuiChildFlags_None);

    ImGui::TextUnformatted(element.label.empty() ? element.id.c_str() : element.label.c_str());
    ImGui::SameLine();
    ImGui::TextDisabled("%s", element.id.c_str());
    ImGui::Separator();

    // 屏幕模式切回元素模式时 selected_ 仍指向上次元素；若它 visible=false，舞台预览会跳过它，
    // 作者会看到"右栏在编辑、舞台上却找不到"的困惑。这里只提示、不自动跳走：
    // 作者可能正要把这个元素设回可见。visible 在本帧 commit 前读取，不存在悬空引用。
    if (!element.visible) {
        ImGui::TextColored(kWarnColor,
                           "该元素当前「不可见」，舞台预览不会显示它；可在下方勾选「可见（运行时"
                           "绘制）」恢复。");
        ImGui::Spacing();
    }

    const ImVec4 accent_vect =
        gal::util::theme_to_imvec4(theme.color(gal::ui::ThemeColor::AccentPrimary));

    if (ImGui::BeginTable("##ui_designer_props_table", 2,
                          ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg,
                          ImVec2(0.0f, 0.0f))) {
        ImGui::TableSetupColumn("项", ImGuiTableColumnFlags_WidthStretch, 0.32f);
        ImGui::TableSetupColumn("值", ImGuiTableColumnFlags_WidthStretch, 0.68f);

        const auto section = [&](const char* title) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::Spacing();
            ImGui::TextColored(accent_vect, "%s", title);
            ImGui::TableNextColumn();
        };
        const auto row = [&](const char* label) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(label);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
        };

        // X/Y/W/H 底层存的是 0..2 归一化量，直接显示 0.060 这种数字作者看不出"在舞台哪个像素"。
        // 这里换算成 720p 基准（1280×720）像素显示与编辑：控件绑临时像素值，改了再反算回归一化。
        // 存储语义与 JSON 格式不变，只改这一层的单位；仍在 commit 之前，element 引用有效。
        const auto row_px = [&](const char* label, float* normalized, bool is_width) {
            const float unit = is_width ? kDesignStageW : kDesignStageH;
            const float lo = is_width ? 0.0f : -2.0f;
            float px = *normalized * unit;
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool edited = ImGui::DragFloat(label, &px, 1.0f, lo * unit, 2.0f * unit, "%.0f px",
                                                 ImGuiSliderFlags_AlwaysClamp);
            if (edited) *normalized = std::clamp(px, lo * unit, 2.0f * unit) / unit;
            return edited;
        };
        const auto rect_tooltip = [](bool width) {
            ImGui::SetTooltip(
                "基于 720p（1280×720）基准舞台的像素%s。底层仍按相对舞台的归一化量（0..2）存储，"
                "换分辨率/舞台尺寸时按比例缩放。",
                width ? "宽度" : "坐标");
        };

        section("基础");
        row("X (px)");
        changed |= row_px("##rect_x_px", &element.rect.x, false);
        rect_tooltip(false);
        row("Y (px)");
        changed |= row_px("##rect_y_px", &element.rect.y, false);
        rect_tooltip(false);
        // 窗口尺寸不落在 rect.w/h（那是 0..2 的归一化量），显示归一化宽高只会误导；
        // 窗口的"宽/高(px)"本就是像素，见下方独立区块。
        if (!is_window) {
            row("宽 W (px)");
            changed |= row_px("##rect_w_px", &element.rect.w, true);
            rect_tooltip(true);
            row("高 H (px)");
            changed |= row_px("##rect_h_px", &element.rect.h, true);
            rect_tooltip(true);
        }

        row("锚点");
        {
            // UiAnchor 的枚举顺序即下拉顺序；新增锚点时必须同步 anchor_name。
            constexpr int kAnchorCount = 7;
            const char* items[kAnchorCount];
            int current = 0;
            for (int i = 0; i < kAnchorCount; ++i) {
                items[i] = gal::ui::anchor_name(static_cast<gal::ui::UiAnchor>(i));
                if (static_cast<int>(element.anchor) == i) current = i;
            }
            if (ImGui::Combo("##anchor", &current, items, kAnchorCount)) {
                element.anchor = static_cast<gal::ui::UiAnchor>(current);
                changed = true;
            }
        }

        if (is_window) {
            // 720p 基准像素；clamp() 夹到 1..4096，validate 对 <64 只给软提示。
            section("窗口尺寸（720p 像素）");
            row("宽 W(px)");
            changed |= ImGui::DragFloat("##window_w_px", &element.window_w_px, 1.0f, 1.0f, 4096.0f,
                                        "%.0f", ImGuiSliderFlags_AlwaysClamp);
            row("高 H(px)");
            changed |= ImGui::DragFloat("##window_h_px", &element.window_h_px, 1.0f, 1.0f, 4096.0f,
                                        "%.0f", ImGuiSliderFlags_AlwaysClamp);
        }

        row("字号（0=自动）");
        changed |= ImGui::DragFloat("##font_size", &element.font_size, 0.5f, 0.0f, 120.0f, "%.1f",
                                    ImGuiSliderFlags_AlwaysClamp);
        row("行距");
        changed |= ImGui::DragFloat("##line_spacing", &element.line_spacing, 0.01f, 0.5f, 4.0f,
                                    "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("文字对齐");
        {
            const char* items[3];
            int current = 0;
            for (int i = 0; i < 3; ++i) {
                items[i] = gal::ui::text_align_name(static_cast<gal::ui::UiTextAlign>(i));
                if (static_cast<int>(element.text_align) == i) current = i;
            }
            if (ImGui::Combo("##text_align", &current, items, 3)) {
                element.text_align = static_cast<gal::ui::UiTextAlign>(current);
                changed = true;
            }
        }
        row("锁定（禁止拖动/缩放）");
        changed |= ImGui::Checkbox("##locked", &element.locked);
        // 运行时按 visible 决定画不画；设计器预览也必须服从，否则作者把元素藏起来了
        // 预览里还在（经典套装的右侧竖列就是靠它隐藏的）。
        row("可见（运行时绘制）");
        changed |= ImGui::Checkbox("##visible", &element.visible);

        section("样式");
        // 视觉套装：扁平（Summer Pockets 绶带/裸排布）还是经典（投影 + 描边 + 圆角）。
        // 这是数据显式声明，渲染层据此分支，不再用 radius/border 的缺失反推作者意图。
        row("视觉套装");
        {
            constexpr int kVariantCount = 2;
            const char* variant_items[kVariantCount] = {"扁平（Summer Pockets）", "经典（胶囊投影）"};
            int current_variant = static_cast<int>(element.style.variant);
            if (current_variant < 0 || current_variant >= kVariantCount) current_variant = 0;
            if (ImGui::Combo("##variant", &current_variant, variant_items, kVariantCount)) {
                element.style.variant = static_cast<gal::ui::UiVariant>(current_variant);
                changed = true;
            }
        }
        // 颜色来源：token 模式跟随主题（换肤自动生效），自定义模式钉死 RGBA。
        // 两行共用一组控件，token < 0 即"自定义"，数据里不需要额外的模式字段。
        const auto color_source = [&](const char* label, int* token, std::uint32_t* rgba) {
            // 四组颜色（填充/边框/文字/悬停）共用同一批控件 ID（##source / ##token_preview
            // / ##custom_color）。不加作用域的话只有第一组响应，改边框色会改到填充色。
            ImGui::PushID(label);
            row(label);
            std::string preview = "自定义颜色";
            if (*token >= 0) {
                gal::ui::ThemeColor current_token{};
                if (gal::ui::theme_color_at(*token, &current_token)) {
                    preview = gal::ui::token_name(current_token);
                }
            }
            bool edited = false;
            if (ImGui::BeginCombo("##source", preview.c_str())) {
                if (ImGui::Selectable("自定义颜色", *token < 0)) {
                    if (*token >= 0) {
                        // 切到自定义时以当前主题色为种子，避免颜色突然跳到全透明。
                        gal::ui::ThemeColor old_token{};
                        if (gal::ui::theme_color_at(*token, &old_token)) {
                            *rgba = context.theme.color(old_token);
                        }
                    }
                    *token = gal::ui::UiStyle::kUseTokenNone;
                    edited = true;
                }
                for (int i = 0; i < static_cast<int>(gal::ui::kThemeColorCount); ++i) {
                    gal::ui::ThemeColor token_color{};
                    if (!gal::ui::theme_color_at(i, &token_color)) continue;
                    ImGui::PushID(i);
                    if (ImGui::Selectable(gal::ui::token_name(token_color), *token == i)) {
                        *token = i;
                        edited = true;
                    }
                    ImGui::PopID();
                }
                ImGui::EndCombo();
            }

            row("  颜色值");
            if (*token >= 0) {
                gal::ui::ThemeColor token_color{};
                const std::uint32_t resolved =
                    gal::ui::theme_color_at(*token, &token_color) ? context.theme.color(token_color) : 0u;
                ImGui::ColorButton("##token_preview", gal::util::theme_to_imvec4(resolved),
                                   ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoDragDrop,
                                   ImVec2(28.0f, 20.0f));
                ImGui::SameLine();
                ImGui::TextDisabled("跟随主题");
            } else {
                float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                const ImVec4 current = gal::util::theme_to_imvec4(*rgba);
                color[0] = current.x;
                color[1] = current.y;
                color[2] = current.z;
                color[3] = current.w;
                if (ImGui::ColorEdit4("##custom_color", color,
                                      ImGuiColorEditFlags_AlphaBar |
                                          ImGuiColorEditFlags_AlphaPreviewHalf)) {
                    *rgba = vec4_to_hex(color);
                    edited = true;
                }
            }
            ImGui::PopID();
            return edited;
        };

        changed |= color_source("填充颜色", &element.style.fill_token, &element.style.fill_rgba);
        changed |= color_source("边框颜色", &element.style.border_token, &element.style.border_rgba);
        changed |= color_source("文字颜色", &element.style.text_token, &element.style.text_rgba);
        changed |= color_source("悬停颜色", &element.style.hover_token, &element.style.hover_rgba);

        section("数值");
        row("填充透明度");
        changed |= ImGui::DragFloat("##fill_alpha", &element.style.fill_alpha, 0.01f, 0.0f, 1.0f,
                                    "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("边框宽度");
        changed |= ImGui::DragFloat("##border_width", &element.style.border_width, 0.25f, 0.0f, 20.0f,
                                    "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("边框透明度");
        changed |= ImGui::DragFloat("##border_alpha", &element.style.border_alpha, 0.01f, 0.0f, 1.0f,
                                    "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("文字透明度");
        changed |= ImGui::DragFloat("##text_alpha", &element.style.text_alpha, 0.01f, 0.0f, 1.0f,
                                    "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("整体不透明度");
        changed |= ImGui::DragFloat("##opacity", &element.style.opacity, 0.01f, 0.0f, 1.0f, "%.2f",
                                    ImGuiSliderFlags_AlwaysClamp);
        row("圆角");
        changed |= ImGui::DragFloat("##radius", &element.style.radius_px, 0.5f, 0.0f, 200.0f, "%.1f",
                                    ImGuiSliderFlags_AlwaysClamp);
        row("内边距 X");
        changed |= ImGui::DragFloat("##padding_x", &element.style.padding_x, 1.0f, 0.0f, 400.0f,
                                    "%.1f", ImGuiSliderFlags_AlwaysClamp);
        row("内边距 Y");
        changed |= ImGui::DragFloat("##padding_y", &element.style.padding_y, 1.0f, 0.0f, 400.0f,
                                    "%.1f", ImGuiSliderFlags_AlwaysClamp);

        // ---- 底板贴图（九宫格）。运行时/预览目前只在对白底板渲染贴图，故仅对该元素
        // 展开这一组控件，避免作者给姓名框设了贴图却在预览与实机都看不到而困惑。 ----
        if (element.id == gal::ui::ui_ids::kDialogueBox) {
            section("底板贴图（九宫格）");
            // 资源下拉：第 0 项 = 无贴图（走纯色/渐变路径），其后是工程里所有 image 资源。
            std::vector<const char*> image_items;
            image_items.push_back("（无贴图）");
            int current_image = 0;
            for (const auto& res : project_->resources) {
                if (res.type != "image") continue;
                if (res.id == element.style.image) {
                    current_image = static_cast<int>(image_items.size());
                }
                image_items.push_back(res.id.c_str()); // resources 本帧不被修改，指针稳定
            }
            row("贴图资源");
            if (ImGui::Combo("##panel_image", &current_image, image_items.data(),
                             static_cast<int>(image_items.size()))) {
                element.style.image =
                    current_image == 0 ? std::string() : std::string(image_items[current_image]);
                changed = true;
            }
            row("贴图不透明度");
            changed |= ImGui::DragFloat("##image_alpha", &element.style.image_alpha, 0.01f, 0.0f,
                                        1.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
            // 四边切片：720p 基准像素，表示贴图四角原样保留的宽度。四边全 0 = 整图拉伸。
            row("切片 左");
            changed |= ImGui::DragFloat("##slice_l", &element.style.slice_l, 1.0f, 0.0f, 400.0f,
                                        "%.1f", ImGuiSliderFlags_AlwaysClamp);
            row("切片 右");
            changed |= ImGui::DragFloat("##slice_r", &element.style.slice_r, 1.0f, 0.0f, 400.0f,
                                        "%.1f", ImGuiSliderFlags_AlwaysClamp);
            row("切片 上");
            changed |= ImGui::DragFloat("##slice_t", &element.style.slice_t, 1.0f, 0.0f, 400.0f,
                                        "%.1f", ImGuiSliderFlags_AlwaysClamp);
            row("切片 下");
            changed |= ImGui::DragFloat("##slice_b", &element.style.slice_b, 1.0f, 0.0f, 400.0f,
                                        "%.1f", ImGuiSliderFlags_AlwaysClamp);
        }

        // ---- 文字描边 / 阴影：对所有元素开放（对白/姓名/选项/功能栏/快捷列运行时都生效）。 ----
        section("文字描边 / 阴影");
        row("描边宽度（0=无）");
        changed |= ImGui::DragFloat("##text_outline_px", &element.style.text_outline_px, 0.25f,
                                    0.0f, 20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("阴影偏移（0=无）");
        changed |= ImGui::DragFloat("##text_shadow_px", &element.style.text_shadow_px, 0.25f, 0.0f,
                                    20.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        row("阴影颜色");
        {
            // 全透明（默认 0x00000000）表示"用内置半透明黑"；作者选了具体色则钉死该色。
            const ImVec4 cur = gal::util::theme_to_imvec4(element.style.text_shadow_rgba);
            float sc[4] = {cur.x, cur.y, cur.z, cur.w};
            if (ImGui::ColorEdit4("##text_shadow_rgba", sc,
                                  ImGuiColorEditFlags_AlphaBar |
                                      ImGuiColorEditFlags_AlphaPreviewHalf)) {
                element.style.text_shadow_rgba = vec4_to_hex(sc);
                changed = true;
            }
            ImGui::TextDisabled("全透明 = 用内置半透明黑");
        }

        if (is_choice_list) {
            // 列表项尺寸只对选项组有意义，画给别的元素反而让人以为改了没效果。
            row("列表项高（0=自动）");
            changed |= ImGui::DragFloat("##item_height", &element.item_height, 1.0f, 0.0f, 400.0f,
                                        "%.1f", ImGuiSliderFlags_AlwaysClamp);
            row("列表项间距");
            changed |= ImGui::DragFloat("##item_gap", &element.item_gap, 0.5f, 0.0f, 200.0f, "%.1f",
                                        ImGuiSliderFlags_AlwaysClamp);
            row("生长方向");
            {
                const char* items[2] = {gal::ui::grow_name(gal::ui::UiGrow::Down),
                                        gal::ui::grow_name(gal::ui::UiGrow::Up)};
                int current = element.grow == gal::ui::UiGrow::Up ? 1 : 0;
                if (ImGui::Combo("##grow", &current, items, 2)) {
                    element.grow = current == 1 ? gal::ui::UiGrow::Up : gal::ui::UiGrow::Down;
                    changed = true;
                }
            }
        }

        ImGui::EndTable();
    }

    if (changed) {
        // DragFloat 的输入框允许手打，这里统一兜住 NaN / 超界（含字号、行距、间距、各 alpha），
        // 别把脏值带进工程数据；clamp() 只在有限值上才有意义，所以顺序不能反。
        sanitize_element(element);
        layout.clamp();
        // 这里不再直接置 dirty_：拖出去又拖回来、或输入被 clamp 回原值时净变化为 0，
        // 属于假阳性。脏标记只由 commit_edit / record_change 在「真的提交了一条历史」时置位
        // （UiEditSession::commit 内部比 JSON，没变就不派发命令、返回 false），与拖动同一条判据。
    }

    // ---- 游戏内功能栏：按钮条目可视化编辑 ----
    // 与运行时 / 舞台预览共用 layout.hud_buttons 这一份唯一数据源。
    // 增删、排序、改文案、控显隐都直接写这份列表并置 changed=true，
    // 由下方「事务收尾」按 frame_before 判定并入一条历史（Ctrl+Z 回到操作前）。
    if (element.id == gal::ui::ui_ids::kHudQuickbar) {
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::TextColored(accent_vect, "功能栏按钮（顺序即从左到右）");
        ImGui::SameLine();
        ImGui::TextDisabled("留空文案 = 用该动作默认文案；占位「无」按钮不可点");
        ImGui::Spacing();

        std::vector<gal::ui::HudQuickbarButton>& buttons = layout.hud_buttons;

        // 预设入口：一键恢复默认 / 切极简模式。
        if (ImGui::Button("恢复默认按钮")) {
            layout.reset_hud_buttons();
            changed = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("应用极简模式")) {
            layout.apply_hud_minimal();
            changed = true;
        }
        ImGui::SameLine();
        ImGui::TextDisabled("极简：存档/读档/记录/自动/设置");

        // 动作下拉的全部可选项（含占位「无」）。
        constexpr int kHudActionCount = 13; // None + 12 个实际动作
        const char* action_items[kHudActionCount];
        for (int a = 0; a < kHudActionCount; ++a) {
            const gal::ui::HudButtonAction value = static_cast<gal::ui::HudButtonAction>(a);
            action_items[a] = value == gal::ui::HudButtonAction::None
                                  ? "（无 / 占位）"
                                  : gal::ui::default_hud_button_label(value);
        }

        if (buttons.empty()) {
            ImGui::TextColored(kWarnColor,
                               "按钮列表为空：舞台预览与运行时会回退到内置默认 12 项。");
        }

        for (int bi = 0; bi < static_cast<int>(buttons.size()); ++bi) {
            gal::ui::HudQuickbarButton& button = buttons[static_cast<std::size_t>(bi)];
            ImGui::PushID(bi);
            ImGui::BeginGroup();
            // 上移 / 下移 / 删除：紧凑的一排小按钮。
            if (ImGui::ArrowButton("##up", ImGuiDir_Up) && bi > 0) {
                std::swap(buttons[static_cast<std::size_t>(bi - 1)], button);
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::ArrowButton("##down", ImGuiDir_Down) &&
                bi + 1 < static_cast<int>(buttons.size())) {
                std::swap(button, buttons[static_cast<std::size_t>(bi + 1)]);
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("删除")) {
                buttons.erase(buttons.begin() + bi);
                changed = true;
                ImGui::EndGroup();
                ImGui::PopID();
                break; // 序号已失效，下一帧重画
            }
            ImGui::SameLine();
            if (ImGui::Checkbox("显示", &button.visible)) changed = true;

            // 动作下拉。
            int action_index = static_cast<int>(button.action);
            ImGui::SetNextItemWidth(140.0f);
            if (ImGui::Combo("动作", &action_index, action_items, kHudActionCount)) {
                button.action = static_cast<gal::ui::HudButtonAction>(action_index);
                changed = true;
            }
            ImGui::SameLine();
            // 文案输入：留空即用动作默认文案（预览 label 已体现兜底）。
            char label_buf[64];
            std::snprintf(label_buf, sizeof(label_buf), "%s", button.label.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("文案", label_buf, sizeof(label_buf))) {
                button.label = label_buf;
                changed = true;
            }
            ImGui::EndGroup();
            ImGui::PopID();
            ImGui::Separator();
        }

        if (ImGui::Button("添加按钮")) {
            gal::ui::HudQuickbarButton added;
            added.action = gal::ui::HudButtonAction::None;
            added.label.clear();
            added.visible = true;
            buttons.push_back(std::move(added));
            changed = true;
        }
    }

    // ---- 事务收尾 ----
    // 本帧有改动但还没开事务（点选下拉、勾选框等"一帧内改完"的控件）：
    // 起点就是 frame_before，这样撤销能回到改动前，而不是改完之后。
    if (changed && !edit_.active() && layout.to_json() != frame_before.to_json()) {
        begin_edit(core::UiEditSession::Kind::Property, selected_id,
                   "ui:prop:" + selected_id + ":" + std::to_string(++edit_serial_),
                   &frame_before);
    }
    // 拖动滑杆时 IsAnyItemActive() 为真，先不提交；松手那一帧再收尾，
    // 于是"一次拖动 = 一条历史"，不会把中间几十帧都写进撤销栈。
    if (edit_.active() && edit_.kind() == core::UiEditSession::Kind::Property &&
        !ImGui::IsAnyItemActive()) {
        commit_edit(context);
    }

    ImGui::Spacing();
    if (ImGui::Button("重置此元素", ImVec2(-FLT_MIN, 0.0f))) {
        if (edit_.active()) commit_edit(context); // 同上：先给未提交事务落账
        gal::ui::UiLayout before = layout;
        layout.reset_element(selected_id);
        record_change(context, std::move(before), "界面：重置「" + element_label(selected_id) + "」");
        // reset_element 可能替换 elements 里的对象，上面取到的 element 引用就此失效，
        // 本帧直接收尾，下一帧重新按 selected_ 取引用。
        ImGui::EndChild();
        return;
    }

    ImGui::Separator();
    draw_validation();

    ImGui::Spacing();
    ImGui::TextDisabled("改动已写入工程数据；保存用菜单栏「工程 → 保存工程」(Ctrl+S)");
    if (dirty_) ImGui::TextColored(kWarnColor, "● 有未保存改动");
    ImGui::EndChild();
}

// 两种模式共用的校验展示：validate() 已覆盖 screens 与 window_*_px，
// 这里只负责把新增问题显示出来，不重写任何校验规则。
void UiDesignerPanel::draw_validation() {
    if (project_ == nullptr) return;
    const std::vector<std::string> issues = project_->ui.validate();
    if (issues.empty()) {
        ImGui::TextDisabled("校验：未发现问题");
        return;
    }
    ImGui::TextUnformatted("校验问题：");
    for (const std::string& issue : issues) {
        // validate() 只给中文人话描述，没有级别字段；这里按"会不会直接错位/丢内容"分色：
        // 提到重叠 / 越界 / 超出的按错误（红），其余按提醒（黄）。
        const bool severe = issue.find("重叠") != std::string::npos ||
                            issue.find("越界") != std::string::npos ||
                            issue.find("超出") != std::string::npos;
        ImGui::PushStyleColor(ImGuiCol_Text, severe ? kDangerColor : kWarnColor);
        ImGui::Bullet();
        ImGui::SameLine();
        ImGui::TextWrapped("%s", issue.c_str());
        ImGui::PopStyleColor();
    }
}

} // namespace gal::editor::ui_imgui
