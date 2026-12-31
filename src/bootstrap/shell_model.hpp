#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "config/validation.hpp"

// One frame of the setup screen, as its Lua has made it. The Lua does not draw: a ShellPainter
// does. So tests look at these values and need no picture. All texts come from the table of
// texts.

namespace osc::bootstrap {

enum class WidgetKind {
    Panel,    // background surface; never focusable
    Image,    // a named bundle image; never focusable
    Heading,  // section title
    Label,    // static text
    Field,    // editable path entry
    Button,   // Browse / Continue / Quit or Back
    Choice,   // the explicit "Retail FA only" route
    Help,     // help text bound to a field
    Status,   // per-field or global validation state
};

const char* widget_kind_name(WidgetKind kind);

// In units of the layout.
struct Rect {
    float x = 0.0f;
    float y = 0.0f;
    float w = 0.0f;
    float h = 0.0f;
};

struct ShellWidget {
    std::string id;  // stable, machine-readable; what tests and Lua key on
    WidgetKind kind = WidgetKind::Label;
    Rect rect;

    // `text_key` is where it comes from.
    std::string text;
    std::string text_key;

    // For a field the path, for a picture its name in the manifest.
    std::string value;
    std::string help_for;  // Help only: the id of the widget it explains

    bool focusable = false;
    bool focused = false;
    bool enabled = true;
    bool checked = false;

    // The name of a color in the manifest. Empty: the usual one.
    std::string colour_role;

    // The name of a size in the manifest. Empty: the usual one.
    std::string text_role;

    // "" or "left", "centre" or "center", "right".
    std::string align;

    // Which end stays when the text is too long: "" as usual, "back" keeps the beginning,
    // "front" keeps the end, as for a path. Only for what has one line: Heading, Button,
    // Choice.
    std::string elide;

    // Pictures only: repeated from left to right at their own height, for a line.
    bool tile = false;

    // Fields only: before which character of `value`. -1 for none.
    int caret = -1;

    // What is wrong with it; `code` is empty if nothing is.
    config::Severity severity = config::Severity::Info;
    std::string code;
};

struct ShellFrame {
    int width = 0;
    int height = 0;
    float scale = 1.0f;

    std::string title;
    std::string language;

    // "" for none, and then the screen cannot be used by the keyboard.
    std::string focus_id;

    // It can be used: everything is loaded and some widget has the focus.
    bool interactive = false;

    // From the dialog itself, not from Lua.
    bool dialog_open = false;

    std::vector<ShellWidget> widgets;

    const ShellWidget* find(std::string_view id) const;
    std::vector<const ShellWidget*> of_kind(WidgetKind kind) const;

    // In the order in which the keyboard goes through them.
    std::vector<std::string> focus_ring() const;
};

}  // namespace osc::bootstrap
