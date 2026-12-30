#pragma once

struct GLFWwindow;

namespace osc::renderer {

/// The sides of the screen the pointer is pushed against: -1 the left or the top one, 1 the
/// right or the bottom one.
struct ScreenSide {
    int x = 0;
    int y = 0;
};

/// Which sides a pointer at (x, y) is at, in a window that fills the screen and is `width` by
/// `height`. The outermost point on each side counts, as in retail (exe 0x00876eea); a pointer
/// on another screen is at none. `above`: how far the screen goes on above the window, which
/// the housing of a MacBook's camera makes it do. The pointer can go there, and that is the
/// top.
ScreenSide screen_side(double x, double y, int width, int height, double above);

/// Whether the window has the whole screen and the keyboard. With `clip`, a pointer that left
/// for another screen is brought back first (ClipCursor, exe 0x00912e40). `side` is where it is
/// pushed then: nowhere while it is held for a drag, when what GLFW gives is how far the mouse
/// went and no place on the screen.
bool pointer_in_full_screen(GLFWwindow* window, bool clip, ScreenSide& side);

/// Gives the window the whole screen, the way of the green button and Control-Command-F on macOS, which
/// then also lead out of it. The system slides it there, for as long as events are being handled.
void fill_screen(GLFWwindow* window);

/// How often a second the screen that has the window shows a picture; 0 if it is on none.
int refresh_rate(GLFWwindow* window);

} // namespace osc::renderer
