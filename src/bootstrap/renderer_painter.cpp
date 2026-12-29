#include "bootstrap/renderer_painter.hpp"

#include <string>

#include "renderer/renderer.hpp"

namespace osc::bootstrap {

// All that can change from frame to frame.
std::string shell_frame_signature(const ShellFrame& frame) {
    std::string s;
    s.reserve(frame.widgets.size() * 24);
    s += frame.focus_id;
    s += '|';
    s += frame.language;
    s += frame.dialog_open ? "#d" : "#-";
    for (const ShellWidget& w : frame.widgets) {
        s += w.id;
        s += ':';
        s += w.value;
        s += ':';
        s += w.text;
        s += w.focused ? 'F' : '.';
        s += w.enabled ? 'E' : '.';
        s += w.checked ? 'C' : '.';
        s += static_cast<char>('0' + static_cast<int>(w.severity));
        // Everything that is drawn has to be in here, or a change would not show.
        s += ':';
        s += std::to_string(w.caret);
        s += ':';
        s += w.align;
        s += ':';
        s += w.colour_role;
        s += ':';
        s += w.text_role;
        s += w.tile ? 'T' : '.';
        s += ';';
    }
    return s;
}

RendererShellPainter::RendererShellPainter(renderer::Renderer& renderer,
                                           int px_w, int px_h)
    : renderer_(renderer), px_w_(px_w), px_h_(px_h) {}

void RendererShellPainter::resize(int px_w, int px_h) {
    if (px_w == px_w_ && px_h == px_h_) return;
    px_w_ = px_w;
    px_h_ = px_h;
    signature_.clear();  // force a re-raster at the new size
}

bool RendererShellPainter::dirty(const ShellFrame& frame) const {
    return image_.empty() || image_.width != px_w_ || image_.height != px_h_ ||
           signature_ != shell_frame_signature(frame);
}

void RendererShellPainter::paint(const ShellFrame& frame,
                                 const BootstrapResources& resources) {
    if (px_w_ <= 0 || px_h_ <= 0) return;

    if (dirty(frame)) {
        image_ = rasterize_shell(frame, resources, px_w_, px_h_);
        signature_ = shell_frame_signature(frame);
        ++rasterizations_;
    }
    if (image_.empty()) return;

    // In every frame, for the window needs a picture each time.
    if (renderer_.present_shell_frame(image_.rgba.data(), image_.width,
                                      image_.height)) {
        ++presents_;
        presented_ = true;
    }
}

}  // namespace osc::bootstrap
