#pragma once

// ---------------------------------------------------------------------------
// RECORD（记录 / 成就）页：全屏双列清单，风格与存档页同一套外壳。
//
// 条目内容由宿主提供：引擎不知道"什么算成就"，只负责把 rows 排成参考图的
// 双列白条（左端青色 NO 徽标 + 右侧正文），并画完成度。
// 参考图（1268×714）实测：行高 29、行距 46、双列、列距 36、
// 左列 x=87..615、右列 x=652..1181、首行 y=132、可见 11 行/列。
// ---------------------------------------------------------------------------

#include "gal/game/game_page.h"

#include <string>
#include <vector>

namespace gal::ui {
struct Theme;
struct UiLayout;
} // namespace gal::ui

namespace gal::game {

struct RecordRow {
    int no = 0;          // 显示的编号（参考图是 NO 173 这种三位数）
    std::string title;   // 主文案
    std::string detail;  // 右侧状态（可空）
    bool unlocked = false;
};

// 画整页（含 StartPage/底栏）。menu 处理 CONFIG/SAVE/LOAD 等跳转；
// 为空时这些按钮保持禁用，BACK 始终可点。
void draw_record_page(bool* visible, const std::vector<RecordRow>& rows, int completion_percent,
                      const gal::ui::Theme& theme, const gal::ui::UiLayout* layout = nullptr,
                      const PageMenuHandler& menu = nullptr);

// 滚动位置（按行计）。宿主在打开页面时重置为 0，避免上次翻到一半的位置残留。
void set_record_scroll(int first_row);
int record_scroll();

} // namespace gal::game
