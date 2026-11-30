#include "gal/game/game_ui.h"

#include "gal/game/audio_bus.h"
#include "gal/game/game_draw.h"
#include "gal/game/game_page.h"
#include "gal/game/game_settings.h"
#include "gal/game/read_marks.h"
#include "gal/game/runtime_stage.h"
#include "gal/game/story_runner.h"
#include "gal/game/ui_kit.h"
#include "gal/game/window_mode.h"
#include "gal/util/color_util.h"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <string_view>

namespace gal::game {
namespace {

using gal::ui::Theme;
using gal::ui::ThemeColor;
using gal::ui::UiAction;
using gal::ui::UiElement;
using gal::ui::UiLayout;
using gal::ui::UiScreen;
using gal::ui::UiScreenItem;

// 公开旧重载（没有 theme/layout 参数）专用的内置主题：薄转发用，不参与窗口路径。
// 窗口路径一律把当前 theme 与 panel_element 显式传给内部实现，
// 不再用帧内全局指针传上下文——嵌套窗口时全局会被清掉，导致内层拿到默认外观。
const Theme& builtin_theme() {
    static const Theme theme = Theme::builtin_dark();
    return theme;
}

// 语言码 -> 展示自称（"zh"->"中文"）。未命中选项表时原样返回码，保证 UI 不出现空文案。
std::string language_label(const std::string& code) {
    for (const LanguageOption& option : language_options()) {
        if (code == option.code) return option.native;
    }
    return code;
}

} // namespace

const UiScreenItem& screen_item(const UiScreen& screen, UiAction action) {
    for (const UiScreenItem& item : screen.items) {
        if (gal::ui::ui_action_from_name(item.action) == action) return item;
    }
    const UiScreen& defaults = UiLayout::default_screen(screen.id);
    if (&defaults != &screen) {
        for (const UiScreenItem& item : defaults.items) {
            if (gal::ui::ui_action_from_name(item.action) == action) return item;
        }
    }
    // 函数内静态：返回的引用必须稳定，且 label 为空表示"没这项"。
    static const UiScreenItem empty;
    return empty;
}

// 内部实现：theme / 元素 / 行宽由调用方显式传入。
// row_width > 0 时用它（全屏页按卡片内宽铺满），否则退回"窗口宽度 - 内边距"，
// 那条旧公式的 480 上限是浮动窗时代的假设，放在全屏卡片里会右边空一大块。
// 设置页的行高与行距：控件实现与卡片高度计算共用同一份，避免"按 40 算高度、
// 实际按 48 画"这种错位。
constexpr float kSettingsRowH = 40.0f;
constexpr float kSettingsRowGap = 8.8f;

// 只有滑杆/开关占一行；恢复默认、关闭是按钮项，由宿主摆。
bool is_settings_control(UiAction action) {
    return action != UiAction::ResetSettings && action != UiAction::Close;
}

static bool draw_settings_widgets_impl(GameSettings& settings, const UiScreen& effective,
                                       const Theme& theme, const UiElement& element,
                                       float row_width = 0.0f, float row_height = kSettingsRowH,
                                       float row_gap_in = kSettingsRowGap) {
    const float p = element.style.padding_x;
    const float pad = (p > 0.0f && std::isfinite(p)) ? std::clamp(p, 0.0f, 64.0f) : 16.0f;
    const float width =
        row_width > 0.0f
            ? std::clamp(row_width, 120.0f, 900.0f)
            : std::clamp((element.window_w_px > 0.0f ? element.window_w_px : 540.0f) - pad * 2.0f,
                         220.0f, 480.0f);
    // 行高由调用方（卡片高度预算）决定，不能再垫一个 20 的下限：否则预算按 14
    // 算、实际按 20 画，矮窗口里控件会越过卡片压到按钮/状态栏上。
    const ImVec2 size(width, row_height > 0.0f ? row_height : 20.0f);

    // 逐行显式定位：控件内部用 InvisibleButton 推进光标，一旦窗口内容区被判定
    // 需要换行，后续行会跳回内容起点（把控件画到卡片外面）。这里每行都重设
    // 起点，行距也由我们自己控制，不依赖 ImGui 的自动折行。
    const ImVec2 start = ImGui::GetCursorScreenPos();
    const float row_gap = std::max(2.0f, row_gap_in);
    float row_y = start.y;

    bool changed = false;
    for (const UiScreenItem& item : effective.items) {
        const UiAction action = gal::ui::ui_action_from_name(item.action);
        const char* label = item.label.c_str();
        if (label[0] == '\0') continue; // 未知/空文案跳过，与 ui_kit 的安全边界一致
        // 恢复默认 / 关闭等按钮项不占行：不推进 row_y，避免中间空出一行。
        const bool is_control = is_settings_control(action);
        if (is_control) ImGui::SetCursorScreenPos(ImVec2(start.x, row_y));
        switch (action) {
            case UiAction::BgmVolume:
                changed |= ui_kit::draw_menu_slider(theme, element, label, &settings.bgm_volume,
                                                    item.min_value, item.max_value,
                                                    item.enabled, size);
                break;
            case UiAction::SfxVolume:
                changed |= ui_kit::draw_menu_slider(theme, element, label, &settings.sfx_volume,
                                                    item.min_value, item.max_value,
                                                    item.enabled, size);
                break;
            case UiAction::VoiceVolume:
                changed |= ui_kit::draw_menu_slider(theme, element, label, &settings.voice_volume,
                                                    item.min_value, item.max_value,
                                                    item.enabled, size);
                break;
            case UiAction::TextSpeed:
                changed |= ui_kit::draw_menu_slider(theme, element, label,
                                                    &settings.text_speed_cps, item.min_value,
                                                    item.max_value, item.enabled, size);
                break;
            case UiAction::AutoDelay:
                changed |= ui_kit::draw_menu_slider(theme, element, label,
                                                    &settings.auto_delay_sec, item.min_value,
                                                    item.max_value, item.enabled, size);
                break;
            case UiAction::SkipUnread:
                changed |= ui_kit::draw_menu_toggle(theme, element, label, &settings.skip_unread,
                                                    item.enabled, size);
                break;
            case UiAction::Fullscreen:
                changed |= ui_kit::draw_menu_toggle(theme, element, label, &settings.fullscreen,
                                                    item.enabled, size);
                break;
            case UiAction::Resolution: {
                // 按钮右侧 hint 显示当前档位；点击循环到下一档（1280×720 → 1600×900 → ...）。
                const std::string current =
                    resolution_label(settings.window_width, settings.window_height);
                if (ui_kit::draw_menu_button(theme, element, label, current.c_str(),
                                             item.enabled, size)) {
                    changed |= cycle_resolution_in(settings, supported_display_modes());
                }
                break;
            }
            case UiAction::UiLanguage: {
                // 按钮右侧 hint 显示当前语言自称（中文 / English）；点击循环到下一项。
                // 只做「选项数据 + 持久化 + 选中态 UI」，字符串翻译待本地化体系接入。
                const std::string current = language_label(settings.ui_language);
                if (ui_kit::draw_menu_button(theme, element, label, current.c_str(),
                                             item.enabled, size)) {
                    changed |= cycle_ui_language(settings);
                }
                break;
            }
            default:
                // 恢复默认 / 关闭等按钮项由宿主绘制，这里不重复画。
                break;
        }
        if (is_control) row_y += size.y + row_gap;
    }
    // 把光标留在最后一行下方，宿主接着摆按钮时不会压住控件。
    ImGui::SetCursorScreenPos(ImVec2(start.x, row_y));
    return changed;
}

bool draw_settings_widgets(GameSettings& settings, const UiScreen* screen) {
    const UiScreen& effective = screen != nullptr
                                    ? *screen
                                    : UiLayout::default_screen(gal::ui::screen_ids::kSettings);
    const UiElement& element = UiLayout::default_element(
        effective.panel_id.empty() ? gal::ui::ui_ids::kSettingsWindow : effective.panel_id);
    return draw_settings_widgets_impl(settings, effective, builtin_theme(), element);
}

bool draw_settings_widgets(GameSettings& settings) {
    return draw_settings_widgets(settings, nullptr);
}

void apply_settings_to_runtime(const GameSettings& settings, RuntimeStage& stage, AudioBus& audio) {
    stage.set_chars_per_second(settings.text_speed_cps);
    stage.set_auto_delay(settings.auto_delay_sec);
    audio.set_volume("bgm", settings.bgm_volume);
    audio.set_volume("sfx", settings.sfx_volume);
    audio.set_volume("voice", settings.voice_volume);
}

void drain_stage_request(RuntimeStage& stage, StoryRunner& runner) {
    const int selected = stage.selected_choice_index();
    if (selected == -2) {
        runner.advance();
    } else if (selected >= 0) {
        runner.choose(static_cast<std::size_t>(selected));
    } else {
        return;
    }
    stage.set_state(&runner.state());
}

void mark_stage_line(const StoryRunner& runner, ReadMarkStore& marks,
                     std::uint64_t* marked_serial) {
    if (marked_serial == nullptr) return;
    const StageState& state = runner.state();
    if (state.text.empty() || state.line_serial == *marked_serial) return;
    *marked_serial = state.line_serial;
    marks.mark_session(ReadMarkStore::hash_of(state.speaker, state.text));
}

void skip_read_lines(RuntimeStage& stage, StoryRunner& runner, const GameSettings& settings,
                     ReadMarkStore& marks, std::uint64_t* marked_serial) {
    if (!runner.state().pending_choices.empty() || runner.state().finished) return;
    if (runner.state().wait_remaining_ms > 0.0) return;

    const auto seen_before = [&runner, &marks]() {
        const StageState& state = runner.state();
        if (state.text.empty()) return false;
        return marks.seen_before(ReadMarkStore::hash_of(state.speaker, state.text));
    };

    int guard = 0;
    while (guard++ < 120 && !runner.state().finished
           && runner.state().pending_choices.empty()) {
        if (!settings.skip_unread && !seen_before()) break;
        runner.advance();
        stage.set_state(&runner.state());
        mark_stage_line(runner, marks, marked_serial);
    }
}

// ---------------------------------------------------------------------------
// 回看 / 设置：都改成全屏页（与存档、记录同一套外壳）。
// 参考图里回看没有标题带与底栏，所以这里只压暗 + 白字列表；
// 设置页没有找到参考图，沿用同一套"深蓝底 + 白色卡片 + 青色标题带"。
// ---------------------------------------------------------------------------

namespace {

// 回看列表：说话人一行（小圆播放标记 + 名字），正文一行，行间一条细横线。
void draw_backlog_rows(const std::vector<BacklogEntry>& entries, float body_h) {
    const ImU32 separator = IM_COL32(255, 255, 255, 46);
    const ImVec4 name_color = ImVec4(214.0f / 255.0f, 246.0f / 255.0f, 252.0f / 255.0f, 1.0f);
    const ImVec4 text_color = ImVec4(1.0f, 1.0f, 1.0f, 235.0f / 255.0f);
    const ImVec4 muted_color = ImVec4(1.0f, 1.0f, 1.0f, 140.0f / 255.0f);

    ImGui::PushStyleColor(ImGuiCol_Separator, ImGui::ColorConvertU32ToFloat4(separator));
    ImGui::BeginChild("##backlog_list", ImVec2(0.0f, body_h), false,
                      ImGuiWindowFlags_NoBackground);
    // 先读上一帧的滚动位置，据此决定这一帧是否跟随到底：新台词自动滚动，
    // 用户主动上翻后不再被强行拉回。
    const bool following = ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4.0f;

    for (const BacklogEntry& entry : entries) {
        if (entry.speaker.empty()) {
            ImGui::PushStyleColor(ImGuiCol_Text, muted_color);
            ImGui::TextWrapped("%s", entry.text.c_str());
            ImGui::PopStyleColor();
        } else {
            const float line_h = ImGui::GetTextLineHeight();
            const float icon = line_h * 0.78f;
            const ImVec2 icon_pos = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(icon, line_h));
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 center(icon_pos.x + icon * 0.5f, icon_pos.y + line_h * 0.5f);
            dl->AddCircleFilled(center, icon * 0.5f, draw::brand_cyan(220), 16);
            dl->AddTriangleFilled(ImVec2(center.x - icon * 0.12f, center.y - icon * 0.22f),
                                  ImVec2(center.x - icon * 0.12f, center.y + icon * 0.22f),
                                  ImVec2(center.x + icon * 0.24f, center.y),
                                  IM_COL32(255, 255, 255, 235));
            ImGui::SameLine(0.0f, icon * 0.55f);
            ImGui::PushStyleColor(ImGuiCol_Text, name_color);
            ImGui::TextUnformatted(entry.speaker.c_str());
            ImGui::PopStyleColor();

            ImGui::Indent(icon * 1.55f);
            ImGui::PushStyleColor(ImGuiCol_Text, text_color);
            ImGui::TextWrapped("%s", entry.text.c_str());
            ImGui::PopStyleColor();
            ImGui::Unindent(icon * 1.55f);
        }
        ImGui::Separator();
    }

    if (following) ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

} // namespace

void draw_backlog_body(const std::vector<BacklogEntry>& entries, const UiScreen* screen) {
    (void)screen; // 回看正文不使用屏幕条目数据；保留参数形态与设置面板一致
    draw_backlog_rows(entries, 0.0f);
}

void draw_backlog_body(const std::vector<BacklogEntry>& entries) {
    draw_backlog_body(entries, nullptr);
}

void draw_settings_window(bool* visible, GameSettings& settings, bool* dirty,
                          const Theme& theme, const UiLayout* layout,
                          const std::function<void()>& on_change,
                          const std::function<void()>& on_persist, const char* hint,
                          const PageMenuHandler& menu) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;

    const UiLayout& effective = layout != nullptr ? *layout : gal::ui::default_layout_ref();
    const UiScreen& screen = effective.screen_or_default(gal::ui::screen_ids::kSettings);
    const PageMetrics m = page_metrics(view.x, view.y);
    const char* title = screen.title.empty() ? "选项设置" : screen.title.c_str();

    if (!begin_page("##settings_page", visible, title, theme, m, PageHeaderStyle::Solid)) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();

    // ---- 白色卡片：设置项是给玩家看的"纸面"，深蓝底上直接放控件会糊 ----
    int control_rows = 0;
    for (const UiScreenItem& item : screen.items) {
        if (is_settings_control(gal::ui::ui_action_from_name(item.action))) ++control_rows;
    }
    // 卡片宽度不能超过视口：380 的下限在窄窗里会把卡片推到屏幕外。
    const float card_w = std::clamp(view.x * 0.46f, std::min(380.0f, view.x - 32.0f), 620.0f);
    const float pad_for_height = std::max(16.0f, card_w * 0.06f);
    // 高度 = 行数×行高 + 行距 + 底部按钮区；超出可用区域时收窄（条目过多时
    // 优先保证按钮可见，宁可压掉卡片内边距也不让按钮掉出屏幕）。
    const float need_h = pad_for_height * 2.0f +
                         static_cast<float>(control_rows) * (kSettingsRowH + kSettingsRowGap) +
                         34.0f + 12.0f;
    const float avail_h = std::max(0.0f, m.status_y - m.body_top - 12.0f);
    const float card_h = std::min(need_h, avail_h);
    // 窗口太矮时按比例压行高，而不是让控件越过卡片压到按钮/状态栏上。
    float row_h = kSettingsRowH;
    float row_gap = kSettingsRowGap;
    if (need_h > avail_h && control_rows > 0) {
        // 预算必须来自真实剩余空间（不能设 60 的下限，否则矮窗里照样压到按钮）。
        const float budget = std::max(0.0f, card_h - pad_for_height * 2.0f - 34.0f - 12.0f);
        const float per = budget / static_cast<float>(control_rows);
        row_h = std::clamp(per * 0.90f, 14.0f, kSettingsRowH);
        row_gap = std::clamp(per * 0.10f, 1.0f, kSettingsRowGap);
    }
    const float card_x = (view.x - card_w) * 0.5f;
    // 居中区域到状态栏上缘为止：body_bottom 含 48px 状态栏，用它会让卡片压上去。
    const float card_y = m.body_top + (m.status_y - m.body_top - card_h) * 0.5f;
    const float pad = std::max(16.0f, card_w * 0.06f);

    dl->AddRectFilled(ImVec2(card_x + 4.0f, card_y + 5.0f),
                      ImVec2(card_x + card_w + 4.0f, card_y + card_h + 5.0f),
                      IM_COL32(0, 0, 0, 56), 8.0f);
    dl->AddRectFilled(ImVec2(card_x, card_y), ImVec2(card_x + card_w, card_y + card_h),
                      IM_COL32(255, 255, 255, 250), 8.0f);

    // 控件宽度直接用卡片内宽，不再让实现自行 clamp 到 480（那是浮动窗时代的假设）。
    const float row_w = card_w - pad * 2.0f;
    ImGui::SetCursorScreenPos(ImVec2(card_x + pad, card_y + pad));
    const UiElement& panel = effective.element_or_default(screen.panel_id);
    if (draw_settings_widgets_impl(settings, screen, theme, panel, row_w, row_h, row_gap)) {
        if (on_change) on_change();
        if (dirty != nullptr) *dirty = true;
    }
    // 拖动过程中不落盘：松手时写一次，避免每帧 IO。
    if (dirty != nullptr && *dirty && !ImGui::IsAnyItemActive()) {
        if (on_persist) on_persist();
        *dirty = false;
    }

    // ---- 卡片底部：恢复默认 / 关闭 ----
    const UiScreenItem& reset = screen_item(screen, UiAction::ResetSettings);
    const UiScreenItem& close = screen_item(screen, UiAction::Close);
    ImGui::SetCursorScreenPos(ImVec2(card_x + pad, card_y + card_h - pad - 34.0f));
    if (ui_kit::action_button(theme, reset.label.empty() ? "恢复默认" : reset.label.c_str())) {
        // 保留界面语言：恢复默认针对玩法/音视听参数，不该把用户选的语言偷偷改回默认。
        settings = GameSettings::reset_preserving_language(settings);
        // 重置会把 fullscreen 复位成 false，但窗口不会自己跟着变——若只改数据，
        // 全屏开关的显示（关）就和真实窗口状态（仍全屏）脱节。这里复用宿主传入的
        // on_change（两端都接了 apply_settings + apply_window_mode）把重置后的
        // 显示模式真实应用一次，让窗口跟随开关：开关回显 == 窗口实际是否全屏。
        // on_change 为空时退化为纯数据重置（仅无窗口上下文的调用点），开关仍与
        // settings 一致，只是不主动动窗口。
        if (on_change) on_change();
        if (dirty != nullptr) *dirty = true;
    }
    ImGui::SameLine(0.0f, 12.0f);
    if (ui_kit::action_button(theme, close.label.empty() ? "关闭" : close.label.c_str(),
                              /*primary=*/true)) {
        *visible = false;
    }

    // ---- 状态栏：参考图在蓝色条上写状态，这里放"改动即保存"的说明 ----
    page_status_base(theme, m);
    {
        ImFont* font = ImGui::GetFont();
        const float size = std::clamp(m.status_h * 0.30f, 10.0f, 17.0f);
        const std::string text = (hint != nullptr && hint[0] != '\0')
                                     ? hint
                                     : "拖动滑杆后自动保存 · 修改立即生效";
        draw::add_text(dl, font, size, ImVec2(m.pad_x + 12.0f, m.status_y + m.status_h * 0.32f),
                       IM_COL32(255, 255, 255, 235), text);
    }

    // ---- 底栏 ----
    PageMenuState state;
    state.enabled[static_cast<int>(PageMenu::Save)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Load)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Config)] = true;
    state.enabled[static_cast<int>(PageMenu::Record)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Title)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Quit)] = menu != nullptr;
    state.enabled[static_cast<int>(PageMenu::Back)] = true;
    state.active[static_cast<int>(PageMenu::Config)] = true;

    const PageMenu hit = page_menu_bar(theme, m, state);
    switch (hit) {
        case PageMenu::None:
        case PageMenu::Config: // 已经在设置页
            break;
        case PageMenu::Back:
            *visible = false;
            break;
        default:
            if (menu) menu(hit);
            break;
    }

    end_page();
}

void draw_backlog_window(bool* visible, const std::vector<BacklogEntry>& entries,
                         const Theme& theme, const UiLayout* layout, const char* hint) {
    const ImVec2 view = ImGui::GetIO().DisplaySize;
    if (view.x < 8.0f || view.y < 8.0f) return;

    const PageMetrics m = page_metrics(view.x, view.y);
    if (!begin_page("##backlog_page", visible, nullptr, theme, m, PageHeaderStyle::Bare)) return;

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = ImGui::GetFont();

    const float pad_x = std::max(24.0f, view.x * 0.035f);
    const float top = view.y * 0.03f;
    const float bottom = view.y * 0.04f;

    // 左上角一行极淡的说明（参考图没有标题带，信息只能压在这里）。
    {
        const float size = std::clamp(view.y * 0.018f, 10.0f, 18.0f);
        std::string meta = "共 " + std::to_string(entries.size()) + " 句";
        if (hint != nullptr && hint[0] != '\0') meta += std::string(" · ") + hint;
        draw::add_text(dl, font, size, ImVec2(pad_x, top), IM_COL32(255, 255, 255, 170), meta);
    }
    const float list_top = top + std::max(18.0f, view.y * 0.035f);

    ImGui::SetCursorScreenPos(ImVec2(pad_x, list_top));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 8.0f));
    ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(1.0f, 1.0f, 1.0f, 0.18f));
    if (entries.empty()) {
        ImGui::TextDisabled("暂无回看内容");
    } else {
        draw_backlog_rows(entries, std::max(40.0f, view.y - list_top - bottom));
    }
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);

    end_page();
}

} // namespace gal::game
