#pragma once

#include <string>

#include "bootstrap/shell_painter.hpp"
#include "bootstrap/shell_raster.hpp"

namespace osc::renderer {
class Renderer;
}

namespace osc::bootstrap {

// By this the painter tells whether to draw anew, so everything that is drawn has to be in it.
// Public for a test.
std::string shell_frame_signature(const ShellFrame& frame);

// Draws the setup screen in the window: a picture made by the CPU (shell_raster.hpp), handed to
// Renderer::present_shell_frame. Only made anew when something has changed.
class RendererShellPainter : public ShellPainter {
public:
    RendererShellPainter(renderer::Renderer& renderer, int px_w, int px_h);

    void paint(const ShellFrame& frame,
               const BootstrapResources& resources) override;

    // True after the first frame.
    bool presented() const { return presented_; }
    int rasterizations() const { return rasterizations_; }
    int presents() const { return presents_; }

    void resize(int px_w, int px_h);

private:
    bool dirty(const ShellFrame& frame) const;

    renderer::Renderer& renderer_;
    int px_w_ = 0;
    int px_h_ = 0;

    RasterImage image_;
    // Of what was drawn last.
    std::string signature_;

    bool presented_ = false;
    int rasterizations_ = 0;
    int presents_ = 0;
};

}  // namespace osc::bootstrap
