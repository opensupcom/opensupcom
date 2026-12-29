#pragma once

#include <string>
#include <vector>

#include "bootstrap/bootstrap_resources.hpp"
#include "bootstrap/shell_model.hpp"

// Draws a frame of the setup screen. Handed in, so that tests run without a window.

namespace osc::bootstrap {

class ShellPainter {
public:
    virtual ~ShellPainter() = default;

    // Once a frame.
    virtual void paint(const ShellFrame& frame,
                       const BootstrapResources& resources) = 0;
};

// Draws nothing and notes what it was asked to draw. For tests.
class NullPainter : public ShellPainter {
public:
    void paint(const ShellFrame& frame,
               const BootstrapResources& resources) override;

    int frames_painted() const { return frames_painted_; }
    // Of the last frame, in their order.
    const std::vector<std::string>& last_widgets() const {
        return last_widgets_;
    }
    // 0 if there was no font to draw with.
    size_t font_bytes() const { return font_bytes_; }

private:
    int frames_painted_ = 0;
    std::vector<std::string> last_widgets_;
    size_t font_bytes_ = 0;
};

}  // namespace osc::bootstrap
