#include "renderer/full_screen.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>

#ifdef __APPLE__
#include <objc/message.h>
// Of GLFW/glfw3native.h, which would bring all of ApplicationServices with it.
extern "C" id glfwGetCocoaWindow(GLFWwindow* window);
#endif

namespace osc::renderer {

ScreenSide screen_side(double x, double y, int width, int height, double above) {
    if (x < 0 || x >= width || y < -above || y >= height) return {};
    return {(x >= width - 1) - (x < 1), (y >= height - 1) - (y < 1)};
}

namespace {

bool fills_screen(GLFWwindow* window) {
    if (glfwGetWindowMonitor(window)) return true;
#ifdef __APPLE__
    // The green button and Control-Command-F are the system's own full screen, of which GLFW
    // knows nothing. NSWindowStyleMaskFullScreen is 1 << 14.
    if (const id cocoa = glfwGetCocoaWindow(window)) {
        const auto style = reinterpret_cast<unsigned long (*)(id, SEL)>(objc_msgSend)(
            cocoa, sel_registerName("styleMask"));
        return (style & (1ul << 14)) != 0;
    }
#endif
    return false;
}

/// What the screen shows that has the window's upper left corner, and how far it goes on above
/// it. Nothing if none has.
const GLFWvidmode* screen_of(GLFWwindow* window, int& above) {
    int wx = 0, wy = 0, count = 0;
    glfwGetWindowPos(window, &wx, &wy);
    GLFWmonitor** monitors = glfwGetMonitors(&count);
    for (int i = 0; i < count; ++i) {
        int x = 0, y = 0;
        glfwGetMonitorPos(monitors[i], &x, &y);
        const GLFWvidmode* mode = glfwGetVideoMode(monitors[i]);
        above = wy - y;
        if (mode && wx >= x && wx < x + mode->width && wy >= y && wy < y + mode->height)
            return mode;
    }
    above = 0;
    return nullptr;
}

} // namespace

void fill_screen(GLFWwindow* window) {
    if (!window || fills_screen(window)) return;
#ifdef __APPLE__
    if (const id cocoa = glfwGetCocoaWindow(window))
        reinterpret_cast<void (*)(id, SEL, id)>(objc_msgSend)(cocoa, sel_registerName("toggleFullScreen:"), nullptr);
#else
    GLFWmonitor* const monitor = glfwGetPrimaryMonitor();
    if (const GLFWvidmode* mode = monitor ? glfwGetVideoMode(monitor) : nullptr)
        glfwSetWindowMonitor(window, monitor, 0, 0, mode->width, mode->height, mode->refreshRate);
#endif
}

int refresh_rate(GLFWwindow* window) {
    int above = 0;
    const GLFWvidmode* mode = window ? screen_of(window, above) : nullptr;
    return mode ? mode->refreshRate : 0;
}

bool pointer_in_full_screen(GLFWwindow* window, bool clip, ScreenSide& side) {
    side = {};
    if (!window || !glfwGetWindowAttrib(window, GLFW_FOCUSED) || !fills_screen(window)) return false;
    if (glfwGetInputMode(window, GLFW_CURSOR) == GLFW_CURSOR_DISABLED) return true;
    int width = 0, height = 0;
    double x = 0, y = 0;
    glfwGetWindowSize(window, &width, &height);
    glfwGetCursorPos(window, &x, &y);
    int above = 0;
    if (y < 0) screen_of(window, above);
    if (clip && width > 0 && height > 0 &&
        (x < 0 || x >= width || y < -above || y >= height)) {
        x = std::clamp<double>(x, 0, width - 1);
        y = std::clamp<double>(y, 0, height - 1);
        glfwSetCursorPos(window, x, y);
    }
    side = screen_side(x, y, width, height, above);
    return true;
}

} // namespace osc::renderer
