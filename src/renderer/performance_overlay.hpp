#pragma once

#include "core/frame_meter.hpp"
#include "core/types.hpp"
#include "renderer/growing_buffer.hpp"
#include "renderer/ui_renderer.hpp" // UIInstance
#include "renderer/ui_viewport.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace osc::renderer {

class FontCache;
struct FontAtlas;

/// What ShowStats puts over a match: the frame rate, where the time of a frame goes, the ticks
/// of the game, with `ShowStats frame` a bar for each of the last frames, and below what the
/// match is and what it runs on. FrameMeter measures it. The figures are written anew four
/// times a second, so it costs little.
class PerformanceOverlay {
public:
    /// What the meter does not know, asked as often as the figures are written.
    struct Facts {
        size_t units = 0, shots = 0;
    };
    /// What the match is, and what it runs on: the lines below the figures, so that one picture
    /// says what a report about speed has to. Asked once a second.
    struct Context {
        std::vector<std::vector<std::string>> lines; ///< each: its facts, with commas between
        std::vector<std::string> strain; ///< what holds the computer back; usually nothing
        u64 memory_mb = 0;               ///< of the process; 0 is not known
    };

    void init(VmaAllocator allocator);
    void destroy() {
        closed();
        instances_.destroy();
    }
    /// `match`: the first of its lines, which only somebody may ask for while the match rests.
    void set_context(std::function<Context()> context,
                     std::function<std::vector<std::vector<std::string>>()> match = {}) {
        context_ = std::move(context);
        match_ = std::move(match);
    }
    /// While it does, and when there is soon something to write.
    void look_at_match();

    /// `white` is a picture of one white pixel; the sizes are the interface's.
    void update(FrameMeter& meter, FontCache& fonts, VkDescriptorSet white, u32 viewport_w,
                f32 pixel_scale, u32 frame_index, const std::function<Facts()>& facts);
    /// With the interface's pipeline bound.
    void render(VkCommandBuffer cmd, VkPipelineLayout layout, const UIViewport& view) const;
    /// It is not shown any more. The log gets what it said last, as it does a second after it
    /// is opened.
    void closed();

    /// Where it is, in the interface's pixels: left, top, width, height.
    struct Box { f32 x = 0, y = 0, w = 0, h = 0; };
    static Box box(FrameMeter::Show shown, u32 viewport_w, size_t lines);

    /// `facts` with commas between, broken into lines no wider than `width`. A fact that is
    /// wider than that alone is cut, with an ellipsis.
    static std::vector<std::string> wrapped(const std::vector<std::string>& facts, f32 width,
                                            const std::function<f32(std::string_view)>& measure);

private:
    struct Run { VkDescriptorSet picture; u32 first, count; };
    enum class Ink { Bright, Quiet, Warning };

    void ask_context(FontCache& fonts);
    void write(FontCache& fonts, Box at, f32 pixel_scale);
    void text(FontAtlas& font, std::string_view text, f32 right, f32 baseline, Ink ink,
              f32 pixel_scale);
    void solid(f32 x, f32 y, f32 w, f32 h, u32 rgb, f32 alpha);
    void chart(const FrameMeter& meter, Box at);
    void log(std::string_view what) const;

    GrowingBuffer instances_;
    std::function<Context()> context_;
    std::function<std::vector<std::vector<std::string>>()> match_;
    std::vector<std::vector<std::string>> of_match_;
    Context said_;                   // what context_ told last
    std::vector<std::string> lines_; // said_, wrapped; the strain last
    size_t strain_lines_ = 0;
    f64 asked_ = -1;
    FrameMeter::Figures figures_now_;
    Facts facts_now_;
    f64 opened_ = -1; // when, or -1 while it is not shown
    bool logged_ = false;
    std::vector<UIInstance> figures_; // written four times a second
    f32 game_name_ = 0;               // where the name of the bars' lower part begins
    std::vector<VkDescriptorSet> figure_pictures_; // of each
    f64 written_ = -1;
    size_t written_lines_ = 0; // of lines_, which can have been asked for since
    FrameMeter::Show written_for_ = FrameMeter::Show::Nothing;
    f32 written_scale_ = 0;
    u32 written_width_ = 0;
    std::vector<UIInstance> quads_;
    std::vector<Run> runs_;
    u32 frame_ = 0;
};

} // namespace osc::renderer
