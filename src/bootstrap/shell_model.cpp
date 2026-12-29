#include "bootstrap/shell_model.hpp"

namespace osc::bootstrap {

const char* widget_kind_name(WidgetKind kind) {
    switch (kind) {
        case WidgetKind::Panel:   return "panel";
        case WidgetKind::Image:   return "image";
        case WidgetKind::Heading: return "heading";
        case WidgetKind::Label:   return "label";
        case WidgetKind::Field:   return "field";
        case WidgetKind::Button:  return "button";
        case WidgetKind::Choice:  return "choice";
        case WidgetKind::Help:    return "help";
        case WidgetKind::Status:  return "status";
    }
    return "unknown";
}

const ShellWidget* ShellFrame::find(std::string_view id) const {
    for (const auto& w : widgets) {
        if (w.id == id) return &w;
    }
    return nullptr;
}

std::vector<const ShellWidget*> ShellFrame::of_kind(WidgetKind kind) const {
    std::vector<const ShellWidget*> out;
    for (const auto& w : widgets) {
        if (w.kind == kind) out.push_back(&w);
    }
    return out;
}

std::vector<std::string> ShellFrame::focus_ring() const {
    std::vector<std::string> out;
    for (const auto& w : widgets) {
        if (w.focusable && w.enabled) out.push_back(w.id);
    }
    return out;
}

}  // namespace osc::bootstrap
