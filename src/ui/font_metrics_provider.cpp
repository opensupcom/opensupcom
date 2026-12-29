#include "ui/font_metrics_provider.hpp"

#include "core/utf8.hpp"

namespace osc::ui {

FontMetricsProvider& FontMetricsProvider::instance() {
    static FontMetricsProvider s_instance;
    return s_instance;
}

bool FontMetricsProvider::get_metrics(const std::string& family, i32 pointsize,
                                      Metrics& out) {
    const auto face = faces_.get(family);
    if (!face) return false;
    out = face->metrics(pointsize);
    return true;
}

f32 FontMetricsProvider::string_advance(const std::string& family, i32 pointsize,
                                        std::string_view text) {
    if (const auto face = faces_.get(family)) return face->advance(text, pointsize);
    return static_cast<f32>(pointsize) * 0.6f * static_cast<f32>(utf8::length(text));
}

} // namespace osc::ui
