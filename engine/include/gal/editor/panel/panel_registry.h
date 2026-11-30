#pragma once

#include "gal/editor/panel/panel.h"

#include <memory>
#include <vector>

namespace gal::editor::panel {

// 面板注册表：编辑器启动时按配置注册全部面板，UI 适配层只消费注册表。
class PanelRegistry {
public:
    void add(std::unique_ptr<Panel> panel, const DockArea& area);
    Panel* find(PanelId id) const;
    const std::vector<std::unique_ptr<Panel>>& panels() const { return panels_; }
    std::vector<Panel*> visible_panels() const;
    std::size_t size() const { return panels_.size(); }

private:
    std::vector<std::unique_ptr<Panel>> panels_;
};

} // namespace gal::editor::panel
