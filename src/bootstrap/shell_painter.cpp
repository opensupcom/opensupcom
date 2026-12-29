#include "bootstrap/shell_painter.hpp"

namespace osc::bootstrap {

void NullPainter::paint(const ShellFrame& frame,
                        const BootstrapResources& resources) {
    ++frames_painted_;
    last_widgets_.clear();
    last_widgets_.reserve(frame.widgets.size());
    for (const auto& w : frame.widgets) last_widgets_.push_back(w.id);

    const BootstrapAsset* font = resources.body_font();
    font_bytes_ = font ? font->bytes.size() : 0;
}

}  // namespace osc::bootstrap
