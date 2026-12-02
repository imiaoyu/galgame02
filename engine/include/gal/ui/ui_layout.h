#pragma once

// ---------------------------------------------------------------------------
// UI 布局契约（作者可编辑的「界面数据」，与 Theme 分离）
//
// 为什么要有这一层：
//   此前对话框 / 姓名框 / 对白区 / 选项按钮 / 推进提示的几何与配色全部是
//   runtime_stage.cpp 里的字面量（舞台高 32%、左边距 6%、圆角 10px……）。
//   作者想"把对话框调窄一点、换个颜色"只能改引擎源码重编译，这跟"可自定义 UI"
//   的产品承诺是直接冲突的。
//
// 设计要点：
//   1. 归一化坐标：rect 相对「16:9 舞台内容区」，(0,0) 左上、(1,1) 右下。
//      与窗口尺寸、DPI、全屏/窗口模式无关，同一份数据在任何分辨率下等价。
//   2. 颜色双通道：token >= 0 时跟随主题（换肤自动生效）；token == -1 时用
//      显式 RGBA（作者想钉死某个颜色时用）。避免"只有一套颜色"的死胡同。
//   3. 像素量以 720p 舞台为基准：radius / padding / border_width 写的是
//      "720p 下的像素"，运行时按 stage_h / 720 缩放，保证不同尺寸观感一致。
//   4. 缺失即默认：老工程没有 ui 字段、或作者删掉了某个元素，取 default_element()，
//      保证任何情况下都能画出来（静默降级，不抛错）。
//   5. 纯数据、不依赖 ImGui / SDL3，因此进 gal_core，编辑器与运行时共用一套实现。
//
// 元素集分两部分：v1 对白场景元素 + 标题菜单 / 暂停菜单 / 存档 / 设置 / 回看
// 五个窗口元素。窗口元素用 720p 基准像素描述尺寸（window_w_px/window_h_px），
// 免去归一化 rect 在不同宽高比下"宽还是窄"的纠结；menu/screen 则是挂在
// 这些面板上的纯数据（UiScreen），供运行时与设计器共用。
// ---------------------------------------------------------------------------

#include "gal/ui/theme.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace gal::ui {

// 元素 id。字符串而非枚举，因为后续屏幕（存档/设置/菜单）要能只加数据不加枚举。
namespace ui_ids {
inline constexpr const char* kDialogueBox = "dialogue.box";   // 对话框底板
inline constexpr const char* kNameBox = "dialogue.name";      // 姓名框
inline constexpr const char* kDialogueText = "dialogue.text"; // 对白文字排版区
inline constexpr const char* kAdvanceHint = "dialogue.hint";  // 右下角推进三角
inline constexpr const char* kChoiceList = "choice.list";     // 选项组（按钮由它派生）
inline constexpr const char* kHudQuickbar = "hud.quickbar";   // 游戏内功能栏（按钮等分派生）
inline constexpr const char* kHudRail = "hud.rail";           // 右侧竖排快捷列（按钮等分派生）
inline constexpr const char* kTitleMenu = "menu.title";       // 标题菜单面板
inline constexpr const char* kPauseMenu = "menu.pause";       // Esc 暂停菜单面板
inline constexpr const char* kSaveWindow = "save.window";     // 存档 / 读档窗口
inline constexpr const char* kSettingsWindow = "settings.window"; // 设置窗口
inline constexpr const char* kBacklogWindow = "backlog.window";   // 回看窗口
} // namespace ui_ids

// 屏幕 id（UiScreen 的键），与面板元素 id 分开：同一面板可被多个屏幕复用。
namespace screen_ids {
inline constexpr const char* kTitle = "title";
inline constexpr const char* kPause = "pause";
inline constexpr const char* kSave = "save";
inline constexpr const char* kSettings = "settings";
inline constexpr const char* kBacklog = "backlog";
// 记录页（RECORD）是全屏页面、没有可拖拽面板，所以默认屏幕表里没有它；
// 作者若要改标题，可以自己在 screens 里加一条 id=record 的屏幕。
inline constexpr const char* kRecord = "record";
} // namespace screen_ids

// 是否五个窗口面板之一（窗口尺寸字段与 validate 规则都与它绑定）。
bool is_window_element(std::string_view id);

// 归一化矩形。语义由 anchor 决定：
//   TopLeft   -> rect.x/y 是左上角
//   BottomCenter -> rect.x 是水平中心，rect.y 是底边（选项组向上生长）
// w / h 为 0 表示「按内容自适应」（目前仅姓名框宽度用到）。
struct UiRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

enum class UiAnchor { TopLeft, TopCenter, TopRight, Center, BottomLeft, BottomCenter, BottomRight };

enum class UiTextAlign { Left, Center, Right };

// 列表生长方向：选项组默认向上（贴着对话框上沿堆叠）。
enum class UiGrow { Down, Up };

// 视觉套装（variant）：让「是否走扁平渲染分支」由数据显式声明，
// 而不是让渲染层用 radius/border 的缺失反推作者意图。
//   Default  经典胶囊风：底板画投影 / 高光 / 描边，控件带圆角。
//   Flat     Summer Pockets 风：无底板投影，选项走绶带、功能栏走裸图标排布。
// 默认值取 Flat：老工程 JSON 没有这个字段时读回 Flat，与引入该字段前的
// Summer Pockets 默认外观逐像素等价（零回归）。
enum class UiVariant { Default, Flat };

const char* variant_name(UiVariant variant);
// 未知字符串返回 UiVariant::Flat（与缺字段同义：保持历史默认外观）。
UiVariant variant_from_name(std::string_view name);

// UiStyle 是否走扁平分支。统一从这里判，渲染层不再各自比较 radius/border。
inline bool is_flat(UiVariant variant) { return variant == UiVariant::Flat; }

const char* anchor_name(UiAnchor anchor);
const char* text_align_name(UiTextAlign align);
const char* grow_name(UiGrow grow);

// 元素样式。颜色用「token 优先、显式色兜底」：
//   fill_token >= 0  -> 取 Theme 里对应 token
//   fill_token == -1 -> 用 fill_rgba
// alpha 与 opacity 都会乘进去，便于做"半透明底板 + 整体淡出"。
struct UiStyle {
    static constexpr int kUseTokenNone = -1;

    int fill_token = kUseTokenNone;
    std::uint32_t fill_rgba = 0x00000000; // 0xRRGGBBAA
    float fill_alpha = 1.0f;

    int border_token = kUseTokenNone;
    std::uint32_t border_rgba = 0x00000000;
    float border_width = 1.0f;  // 720p 基准像素，0 = 不画边框
    float border_alpha = 1.0f;

    int text_token = kUseTokenNone;
    std::uint32_t text_rgba = 0xFFFFFFFF;
    float text_alpha = 1.0f;

    // 列表/按钮的悬停色（仅 choice.list 使用；token 为 -1 且 rgba 全 0 时表示不变化）
    int hover_token = kUseTokenNone;
    std::uint32_t hover_rgba = 0x00000000;

    float radius_px = 8.0f;   // 720p 基准像素
    float padding_x = 0.0f;   // 720p 基准像素
    float padding_y = 0.0f;
    float opacity = 1.0f;     // 0..1，整体透明度

    // 视觉套装：扁平（Summer Pockets）还是经典（胶囊投影/描边）。
    // 由数据显式声明，渲染层据此分支，不再用 radius/border 的数值反推。
    UiVariant variant = UiVariant::Flat;

    // ---- 九宫格贴图底板（作者主动填 image 才生效，默认走纯色/渐变路径）----
    // 资源名（工程资源表里的 id，如 "ui/dialog_box"）。空串 = 不用贴图。
    // 运行时通过 texture_lookup_ 回调解析；查不到纹理时回落纯色，绝不报错。
    std::string image;
    // 九宫格四边边距：720p 基准像素，表示"贴图四角原样保留的宽度"。
    // 四边为 0 = 不切片，整张图拉伸铺满底板。运行时与设计器共用 nine_slice_rects。
    float slice_l = 0.0f;
    float slice_r = 0.0f;
    float slice_t = 0.0f;
    float slice_b = 0.0f;
    // 贴图整体透明度（0..1）：< 1 时贴图与下面的纯色 fill 叠加，做"着色底板"。
    float image_alpha = 1.0f;

    // ---- 文字描边 / 阴影（默认全 0 = 沿用各处既有的柔和投影，零回归）----
    float text_outline_px = 0.0f;   // 720p 基准像素，0 = 无描边
    float text_shadow_px = 0.0f;    // 720p 基准像素，0 = 无附加阴影
    // 阴影颜色 0xRRGGBBAA。默认全 0 表示"用内置半透明黑"，作者可钉死任意色。
    std::uint32_t text_shadow_rgba = 0x00000000u;
};

struct UiElement {
    std::string id;
    std::string label; // 编辑器显示名（中文），不参与渲染语义
    UiRect rect;
    UiAnchor anchor = UiAnchor::TopLeft;
    UiStyle style;
    float font_size = 0.0f;   // 720p 基准像素；0 = 按舞台高度自动推导
    float line_spacing = 1.45f;
    float item_height = 0.0f; // 720p 基准像素；0 = 自动（仅列表用）
    float item_gap = 0.0f;    // 720p 基准像素；仅列表用
    UiTextAlign text_align = UiTextAlign::Left;
    UiGrow grow = UiGrow::Down;
    bool locked = false;      // 编辑器里禁止拖动/缩放（防止误改底板）
    // 运行时是否绘制/命中。用于"某个套装不需要这块 UI"（例如经典套装没有右侧竖列），
    // 隐藏后数据仍保留，切回对应套装即可恢复，不必删元素再重建。
    bool visible = true;

    // 窗口专用：720p 基准像素尺寸，0 = 非窗口元素 / 沿用 rect.w/h 的归一化语义。
    // 注意这是像素量，不能用 rect 的 [0,2] 区间夹取。
    float window_w_px = 0.0f;
    float window_h_px = 0.0f;
};

// 屏幕上的控件种类。Button 点击触发 action；Slider/Toggle 携带数值区间。
enum class UiItemKind { Button, Slider, Toggle };

const char* item_kind_name(UiItemKind kind);
bool item_kind_from_name(std::string_view name, UiItemKind* out); // 未知返回 false

// 控件动作。落盘用小写下划线字符串，运行时用此枚举分派；未知字符串归 None。
// "auto_load" 是独立动作（AutoLoad）：默认存档屏幕里 hint="auto" 仅用于展示。
// 设计器通过 ui_action_name 枚举非空名字，新增动作会自动出现在下拉框里。
enum class UiAction {
    None,
    NewGame,
    Continue,
    Settings,
    Quit,
    Resume,
    Save,
    Load,
    AutoLoad,
    Delete,
    BackToTitle,
    Close,
    SortBySlot,
    SortByRecent,
    BgmVolume,
    SfxVolume,
    VoiceVolume,
    TextSpeed,
    AutoDelay,
    SkipUnread,
    Fullscreen,
    Resolution,
    UiLanguage,
    ResetSettings,
    Backlog,
    ToggleAuto,
    ToggleSkip,
    Hide,
    Gallery
};

const char* ui_action_name(UiAction action);       // None 返回空串
UiAction ui_action_from_name(std::string_view name); // 未知返回 None

struct UiScreenItem {
    std::string label;
    std::string action;  // 动作名（如 "new_game"），空串 = None
    std::string hint;    // 快捷键 / 补充说明（如 "Esc"、"auto"）
    bool enabled = true;
    UiItemKind kind = UiItemKind::Button;
    float min_value = 0.0f; // Slider 区间；Toggle 也可用 0/1 表示关/开
    float max_value = 1.0f;
};

struct UiScreen {
    std::string id;
    std::string title;
    std::string panel_id;             // 对应的 UiElement.id
    std::vector<UiScreenItem> items;
    int columns = 0;                  // 网格列数，0 = 设计器/运行时自行决定
};

// 游戏内功能栏（hud.quickbar）单个按钮的动作。放在 gal::ui（纯数据层）而不是
// gal::game::HudAction，因为 UiLayout 要序列化它、设计器要下拉编辑它；
// 运行时按名字把它映射回 HudAction 分派（见 runtime_stage.cpp 的 to_hud_action）。
// None = 占位（点击无响应），用于作者暂时不想启用某个槽位。
enum class HudButtonAction {
    None,
    QuickSave,
    QuickLoad,
    Save,
    Load,
    Back,
    Auto,
    Skip,
    Title,
    Quit,
    Settings,
    Record,
    Hide,
};

const char* hud_button_action_name(HudButtonAction action);        // None 返回空串
HudButtonAction hud_button_action_from_name(std::string_view name); // 未知返回 None

// 功能栏按钮条目：作者可增删、排序、改文案、控显隐。
// label 为空串时运行时/设计器用该动作的默认文案（default_hud_button_label），
// 这样"只想换个顺序"的作者不必逐项重填文案。
struct HudQuickbarButton {
    HudButtonAction action = HudButtonAction::None;
    std::string label;   // 空串 = 用动作默认文案
    bool visible = true;
};

// 内置 UI 套装（主题预设）：一个 id 同时决定「一套排版数值 + 一套配色」。
// 作者可以整套切换而不必逐项改 token；切换后仍可单独微调，preset 字段只记录来源。
//   classic         旧胶囊风：半透明圆角底板 + 列表式选项 + 胶囊功能栏（红黑默认主题）
//   summer_pockets  《Summer Pockets》风：无底板白字 + 绶带选项 + 底部 12 图标栏 + 右侧竖列
struct UiPreset {
    const char* id = "";
    const char* name = "";
    const char* description = "";
};
const std::vector<UiPreset>& ui_presets();
const UiPreset* find_ui_preset(std::string_view id);
// 未知 id 返回 summer_pockets（当前默认外观）。
std::string normalize_ui_preset(std::string_view id);

// 一份工程的 UI 布局。元素按 id 查找；顺序即编辑器列表顺序。
struct UiLayout {
    int version = 1;
    std::string name = "default";
    // 这套布局来自哪个内置套装。只用于"记住来源/一键切回"，不参与运行时分支。
    std::string preset = "summer_pockets";
    std::vector<UiElement> elements;
    std::vector<UiScreen> screens;

    // 游戏内功能栏（hud.quickbar）的按钮条目。空 = 未配置，访问接口回退内置默认。
    // 这是「运行时绘制 / 设计器预览 / 命中分派」三处共用的唯一数据源。
    std::vector<HudQuickbarButton> hud_buttons;

    const UiElement* find(std::string_view id) const;
    UiElement* find(std::string_view id);

    // 取元素；缺失时返回内置默认值（只读静态对象），调用方无需判空。
    const UiElement& element_or_default(std::string_view id) const;

    const UiScreen* find_screen(std::string_view id) const;
    UiScreen* find_screen(std::string_view id);
    // 取屏幕；缺失时返回内置默认屏幕，未知 id 返回静态空屏幕。
    const UiScreen& screen_or_default(std::string_view id) const;
    static const UiScreen& default_screen(std::string_view id);
    // 单个屏幕恢复默认（编辑器「重置此屏幕」）。
    void reset_screen(std::string_view id);

    // 功能栏按钮：内置默认 12 项（与改造前的固定按钮等价）。
    static const std::vector<HudQuickbarButton>& default_hud_buttons();
    // 恢复默认按钮集合（编辑器「恢复默认按钮」）。
    void reset_hud_buttons();
    // 极简模式：只保留最常用按钮（存档 / 读档 / 记录(回看) / 自动 / 设置）。
    void apply_hud_minimal();

    // 补齐缺失元素与缺失的默认屏幕（老工程 / 作者删除后恢复），已存在的字段不动。
    void ensure_defaults();
    // 单个元素恢复默认（编辑器「重置此元素」）。
    void reset_element(std::string_view id);
    // 全部恢复默认（元素与屏幕一起）。
    void reset_to_default();

    // 数值夹取到合法区间（JSON 手改、滑杆越界、负数尺寸都会在这里收敛）。
    void clamp();
    // 人话问题列表：空表示没发现问题。只报"会让用户看到错位/丢内容"的情况。
    std::vector<std::string> validate() const;

    // 版本化 JSON。from_json 失败不改动 *this（先解析到临时对象）。
    std::string to_json() const;
    bool from_json(const std::string& text, std::string* error);

    // 与当前运行时外观等价的默认布局（数值来源见 runtime_stage.cpp 的历史常量）。
    static UiLayout default_layout();
    // 某套装的全套默认布局。未知 id 走 default_layout()。
    static UiLayout preset_layout(std::string_view preset_id);
    static const UiElement& default_element(std::string_view id);
};

// 切套装时的合并：以「新套装生成的排版 + 旧布局的作者屏幕条目」组成最终布局。
//
// 为什么需要它：preset_layout(id) 是整套重算，会把默认 screens 一起带进来；
// 直接赋给 project.ui 会抹掉作者改过的标题菜单文案 / 存档列数 / 设置页开关，
// 只能 Ctrl+Z。切套装的语义应当是「只换元素排版与配色」，screens 属于作者的
// 内容定制，必须原样保留。
//
// 取舍（有意为之，作者编辑优先）：
//   - 整套 screens 用 old_screens，不按 id 逐条挑选：作者加的自定义屏幕
//     （例如 record）、以及同 id 但内容与默认不同的屏幕都原样带走。
//   - 新套装若删掉/隐藏了某 panel_id 对应的元素，该屏幕会按新元素表渲染；
//     这是可接受的小概率情况，且 validate 会给出提示。
//   - 元素的逐项微调（作者拖过的位置、改过的颜色）不在本轮保留范围：
//     preset_layout 整套重算数值，逐字段合并歧义大、易错，先聚焦 screens。
UiLayout merge_preserving_screens(const UiLayout& new_layout,
                                  const std::vector<UiScreen>& old_screens);

// 默认布局的只读单例引用。函数内 static，消除各模块各存一份默认布局副本。
const UiLayout& default_layout_ref();

// 颜色解析：token 优先，显式色兜底，最后乘 alpha 与 opacity。
// 返回 0xRRGGBBAA。theme 为 nullptr 时直接用显式色。
std::uint32_t resolve_color(const Theme* theme, int token, std::uint32_t rgba, float alpha,
                            float opacity);

// 720p 基准像素 -> 当前舞台像素。
inline float scale_px(float px_720, float stage_height) {
    return px_720 * (stage_height / 720.0f);
}

// 缩放基准下限（720p 基准）。舞台高度低于它时，缩放系数不再继续往下走。
//
// 为什么需要它：线性缩放 px_720 * (stage_h/720) 在极小窗下会把 padding / radius /
// border 压成一团（stage_h=240 时系数 0.33，8px 圆角只剩 2.7px、按钮内边距几乎消失），
// 文字与底板挤在一起不可读。给一个 480p 的下限后，系数最低 0.667，小窗里 UI 仍然
// 完整可辨，只是整体偏大——比被压垮好得多。720p（1.0）/1080p（1.5）都在下限之上，
// 完全不受影响。
inline constexpr float kMinStageScaleHeight = 480.0f;

// 720p 基准像素 -> 当前舞台像素，但缩放基准不低于 kMinStageScaleHeight。
// 运行时与编辑器预览必须共用这一份（WYSIWYG），不要各自再写 stage_h/720。
inline float stage_scale(float px_720, float stage_height) {
    const float baseline = std::max(stage_height, kMinStageScaleHeight);
    return px_720 * (baseline / 720.0f);
}

// 解算后的屏幕矩形（相对舞台左上角的像素坐标）。
// 运行时用它画、编辑器用它画选框与命中——几何只有这一份实现，
// 避免"编辑器预览和实机位置不一样"这类只在截图对比时才发现的 bug。
struct PixelRect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
};

// 归一化 rect + anchor -> 舞台像素矩形。
//   w/h 允许为 0：此时返回的 w/h 为 0，由调用方按内容自适应（如姓名框宽度）。
PixelRect resolve_rect(const UiElement& element, float stage_w, float stage_h);

// 窗口面板的像素矩形。x/y 仍是 0..1 视口归一化位置，anchor 决定它们指向
// 矩形的哪一部分；尺寸优先取 window_*_px（按 view_h 做 720p 缩放），
// 为 0 时退回 rect.w/h * view_w/view_h，保证旧数据可画。
// 原点相对视口左上角。
PixelRect resolve_window_rect(const UiElement& element, float view_w, float view_h);

// ---------------------------------------------------------------------------
// 九宫格切片：运行时绘制与设计器预览共用这一份几何解算（WYSIWYG）。
// 纯数据、不依赖 ImGui / SDL3，因此进 gal_core。
// ---------------------------------------------------------------------------
constexpr int kNineSliceCells = 9;

// 九宫格的 4 个边距（已换算成"当前底板像素"与"源贴图像素"两套）。
// UiStyle 里存的是 720p 基准像素；这里同时给出目标矩形用的舞台像素
// 与源矩形用的贴图像素，调用方无需再各自换算，避免两端切法不一致。
struct NineSlice {
    float dest_l = 0.0f; // 目标（底板）左边距，舞台像素
    float dest_r = 0.0f;
    float dest_t = 0.0f;
    float dest_b = 0.0f;
    float src_l = 0.0f;  // 源（贴图）左边距，贴图像素
    float src_r = 0.0f;
    float src_t = 0.0f;
    float src_b = 0.0f;
};

// 九宫格里某一格：目标矩形（底板上的位置）+ 源矩形（贴图上的取样区，像素）。
// 调用方按纹理尺寸把 src 换算成 0..1 UV（注意 Y 翻转）。
struct NineSliceCell {
    PixelRect dest;
    PixelRect src; // 单位是贴图像素
};

// 把 box（底板矩形，任意像素坐标）按 4 边切片拆成 9 个 (目标, 源) 格子。
//   - slice 边距以 720p 基准像素给出，内部按 stage_h 缩放到底板像素、
//     按 tex 尺寸换算到源像素；tex_w/tex_h <= 0 时源边距退化为 0（整图）。
//   - 边距会被夹到不超过底板/贴图对应边的一半，避免矩形反转。
//   - slice 全 0 时退化为"整图拉伸铺满"：只有中心格非退化，四角/四边为 0 宽高。
// 输出顺序固定：0..8 = 左上、上、右上、左、中、右、左下、下、右下。
void nine_slice_rects(const PixelRect& box, float tex_w, float tex_h, float slice_l,
                      float slice_r, float slice_t, float slice_b, float stage_h,
                      NineSlice* out_slice, NineSliceCell* out_cells);

// 自动字号：element.font_size == 0 时使用。按元素 id 决定比例与上下限，
// 运行时与设计器共用——否则"预览字号"和"实机字号"会各算一套（审查发现的 WYSIWYG 缺口）。
float auto_font_size(std::string_view id, float stage_height);

// 文本在框内的左起点：按 Left/Center/Right 计算。padding 为单侧内边距（已是像素）。
float aligned_text_x(UiTextAlign align, float box_x, float box_w, float text_w, float padding);

// 元素的可视/可交互矩形：
//   - 列表元素（choice.list）返回所有按钮的并集——按钮向上生长时，list 自身
//     的 rect 高度为 0，若编辑器直接拿 resolve_rect 画选框/命中，会出现
//     "选框在按钮下方 209px""拖第一帧整体上跳"这类错位（审查 R1）。
//   - 其它元素等价 resolve_rect。
// list_count <= 0 时退化为 resolve_rect。
PixelRect element_visual_rect(const UiElement& element, float stage_w, float stage_h,
                              int list_count);

// 功能栏按钮数量与文案：运行时绘制、设计器预览、宿主动作分派必须共用同一份，
// 否则新增一个按钮要改三处，且文案与命中会错位。
//
// 无参版本 = 内置默认按钮集合（老工程 / 未配置时的外观，单测锚定它）；
// 带布局版本 = 从 layout.hud_buttons 读取，只统计 visible 条目（作者可配置的那份）。
// 两者共享同一份默认数据：default_hud_buttons()。
int hud_button_count();
const char* hud_button_label(int index); // 越界返回空串

// 从布局读取功能栏（作者可配置）。布局未配置（hud_buttons 为空）时回退内置默认。
int hud_button_count(const UiLayout& layout);
// 第 visible 序号 index 的动作与文案；越界返回 None / 空串。
HudButtonAction hud_button_action(const UiLayout& layout, int index);
const char* hud_button_label(const UiLayout& layout, int index);
// 某动作的默认文案（label 为空时的兜底）；None / 未知返回空串。
const char* default_hud_button_label(HudButtonAction action);

// 右侧竖排快捷列（关闭 / 语音 / 记录 / 锁定）：与功能栏同一套契约，
// 只是纵向等分。预览、命中、运行时必须共用同一份几何。
int rail_button_count();
const char* rail_button_label(int index); // 越界返回空串

// 功能栏里「返回」这一项的下标：引擎没有历史回退，运行时与设计器都必须把它
// 画成禁用态。放常量而不是各自写 4，改顺序时两处不会错位。
inline constexpr int kHudBackButtonIndex = 4;

// 运行时功能栏是否隐藏某个动作的按钮。
// 「返回」(Back) 依赖历史回退栈，而引擎目前没有回退能力——它只会画成禁用态占一格，
// 玩家点了没反应，看起来像坏掉的按钮。因此在运行时直接不画它、不占等分格
// （其余按钮重新均分整条栏），而不是画一个灰的空位。
// 设计器「界面设计」预览仍显示它（作者需要看到完整可配置集合，才能决定开/关/排序），
// 故此规则只用于运行时绘制与命中，不进数据层（hud_buttons 数据与 JSON 保持 12 项不变）。
inline bool hud_button_runtime_hidden(HudButtonAction action) {
    return action == HudButtonAction::Back;
}

// 推进提示三角的尺寸（像素）：运行时与设计器共用。
// 取 min(h, w*0.5)，让作者调宽高都能看到变化，同时不超过元素自身高度。
float advance_tip_size(const UiElement& element, float stage_w, float stage_h);

// 功能栏里第 index 个按钮的矩形（共 count 个，横向等分）。
// 与 choice_item_rect 同理：运行时绘制、命中、设计器预览必须共用同一份几何。
PixelRect hud_button_rect(const UiElement& bar, float stage_w, float stage_h, int index,
                          int count);

// 竖排快捷列第 index 个按钮的矩形（共 count 个，纵向等分，右对齐）。
PixelRect rail_button_rect(const UiElement& rail, float stage_w, float stage_h, int index,
                           int count);

// 选项组里第 index 个按钮的矩形（共 count 个）。
// 依据 choice.list 的 rect / item_height / item_gap / grow 计算，
// 保证运行时命中、运行时绘制、编辑器预览三处完全一致。
PixelRect choice_item_rect(const UiElement& list, float stage_w, float stage_h, int index,
                           int count);

// ---------------------------------------------------------------------------
// 命中框：把「算出所有可点区域」抽成只读纯函数。
//
// 此前命中框靠 draw() 画按钮时的副作用累积（hud_hits_.push_back / choice_hits_.
// push_back），生命周期绑定在"这一帧 draw 走过了按钮分支"——draw 提前 return、
// 走了另一分支或被 continue 跳过时命中就失效或过期。现在绘制与命中各自调用
// 下面这几个纯函数，命中不再依赖绘制顺序。
//
// 这些函数只返回几何（相对舞台左上角的像素矩形），不做动作分派：
//   - choice 含出现动画的 rise 偏移（命中矩形 = 最终绘制矩形，含 rise）；
//   - hud/rail 返回全部按钮（含占位/禁用项），调用方按"None / Back / Voice
//     不注册命中"过滤，几何与绘制逐格一致。
// ---------------------------------------------------------------------------

// 选项组所有按钮的命中矩形（含 rise 偏移）。count <= 0 时为空。
std::vector<PixelRect> choice_hit_rects(const UiElement& list, float stage_w, float stage_h,
                                        int count, float rise);

// 功能栏所有按钮的命中矩形（按可见按钮顺序，含占位/禁用项）。count 由调用方从
// layout.hud_buttons 取（未配置时回退内置默认），几何只依赖 bar 元素本身。
std::vector<PixelRect> hud_hit_rects(const UiElement& bar, float stage_w, float stage_h,
                                     int count);

// 右侧竖排快捷列所有按钮的命中矩形（固定 4 项，含禁用项）。
std::vector<PixelRect> rail_hit_rects(const UiElement& rail, float stage_w, float stage_h);

// token 索引 <-> ThemeColor。编辑器下拉框用；越界返回 false。
bool theme_color_at(int index, ThemeColor* out);
int theme_color_index(ThemeColor color);

} // namespace gal::ui
