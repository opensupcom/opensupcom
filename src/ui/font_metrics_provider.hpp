#pragma once

#include "ui/typeface.hpp"

namespace osc::ui {

/// How large text is, for the layout; renderer::FontCache draws it. Both take their numbers
/// from a Typeface. Needs no GPU.
class FontMetricsProvider {
public:
    using Metrics = Typeface::Metrics;

    void set_vfs(const vfs::VirtualFileSystem* vfs) { faces_.set_vfs(vfs); }

    /// False if the font cannot be loaded.
    bool get_metrics(const std::string& family, i32 pointsize, Metrics& out);

    /// In pixels. Without any font file it is an estimate: 0.6 of the size a character.
    f32 string_advance(const std::string& family, i32 pointsize,
                       std::string_view text);

    static FontMetricsProvider& instance();

private:
    Typefaces faces_;
};

} // namespace osc::ui
