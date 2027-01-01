#pragma once
// The whole renderer with a window that no screen shows, for what only a
// complete frame can answer. A test that makes a RealWindow asks GpuProbe first
// and skips without a GPU. It uses GLFW's platform without a screen, so
// nothing appears and nothing takes the keyboard.

#include <catch2/catch_test_macros.hpp>

#include "gpu_probe.hpp"

#include "renderer/renderer.hpp"

#include <GLFW/glfw3.h>

#include <cstdlib>
#include <memory>
#include <string>
#include <vector>

namespace osc::test {

class RealWindow {
public:
    /// `pixels` a point: 2 is a Retina screen.
    RealWindow(u32 width, u32 height, int pixels = 1)
        : renderer_(std::make_unique<renderer::Renderer>()) {
#ifdef _WIN32
        _putenv_s("OSC_NO_SCREEN", std::to_string(pixels).c_str());
#else
        setenv("OSC_NO_SCREEN", std::to_string(pixels).c_str(), 1);
#endif
        renderer::set_headless(false);
        renderer::set_hidden_window(true);
        REQUIRE(renderer_->init(width, height, "osc_tests"));
        renderer_->init_ui_caches(nullptr);
    }
    ~RealWindow() { renderer_->shutdown(); }
    RealWindow(const RealWindow&) = delete;
    RealWindow& operator=(const RealWindow&) = delete;

    renderer::Renderer& renderer() { return *renderer_; }
    void resize(u32 width, u32 height) {
        glfwSetWindowSize(renderer_->window(), static_cast<int>(width),
                          static_cast<int>(height));
        renderer_->poll_events(0);
        renderer_->move_camera(0);
    }
    /// The mouse moves there. The platform without a screen tells nobody of it.
    void point_at(double x, double y) { renderer_->ui_dispatch().on_cursor_pos(x, y); }
    /// The picture shown last.
    struct Picture {
        std::vector<u8> rgba;
        u32 width = 0, height = 0;
        /// 0xRRGGBB
        u32 at(u32 x, u32 y) const {
            const u8* p = rgba.data() + (size_t{y} * width + x) * 4;
            return u32{p[0]} << 16 | u32{p[1]} << 8 | p[2];
        }
    };
    Picture picture() {
        Picture out;
        REQUIRE(renderer_->capture_frame(out.rgba, out.width, out.height));
        return out;
    }

private:
    std::unique_ptr<renderer::Renderer> renderer_;
};

} // namespace osc::test
