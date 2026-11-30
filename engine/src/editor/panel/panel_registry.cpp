#include "gal/editor/panel/panel_registry.h"

namespace gal::editor::panel {

void PanelRegistry::add(std::unique_ptr<Panel> panel, const DockArea& area) {
    if (panel == nullptr) return;
    panel->set_area(area);
    panels_.push_back(std::move(panel));
}

Panel* PanelRegistry::find(PanelId id) const {
    for (const auto& panel : panels_) {
        if (panel->id() == id) return panel.get();
    }
    return nullptr;
}

std::vector<Panel*> PanelRegistry::visible_panels() const {
    std::vector<Panel*> result;
    for (const auto& panel : panels_) {
        if (panel->visible()) result.push_back(panel.get());
    }
    return result;
}

} // namespace gal::editor::panel
