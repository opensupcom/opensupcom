#include "renderer/performance_overlay.hpp"
#include "renderer/draw_counter.hpp"
#include "renderer/font_cache.hpp"

#include "core/utf8.hpp"

#include <spdlog/fmt/fmt.h>
#include <spdlog/fmt/ranges.h>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>

namespace osc::renderer {
namespace {

// In the interface's pixels.
constexpr f32 PAD = 8, COLUMN = 68, ROW = 31, LINE = 14;
constexpr int COLUMNS = 5, ROWS = 4;
constexpr f32 WIDTH = 2 * PAD + COLUMNS * COLUMN;
constexpr f32 FIGURES = ROWS * ROW;
constexpr f32 CHART = 52, CHART_MS = 26; // its height, and what that is
constexpr f32 SCALE = 26;                // the room for its numbers
constexpr f64 WRITE_EVERY = 0.25, ASK_EVERY = 1; // seconds

constexpr u32 PANEL = 0x101010, GRID = 0xffffff;
constexpr u32 GOOD = 0x0aac23, SLOW = 0xfbb315, BAD = 0xdc3c3d, GAME = 0x338ced;

std::string many(f64 n) {
    return n >= 999.5e3 ? fmt::format("{:.2f} M", n / 1e6)
         : n >= 9999.5  ? fmt::format("{:.0f} k", n / 1e3)
                        : fmt::format("{:.0f}", n);
}

std::string ms(f64 value) { return fmt::format("{:.1f} ms", value); }

std::string gigabytes(u64 megabytes) {
    return fmt::format("{:.2f} GB", static_cast<f64>(megabytes) / 1024);
}

/// The line its bars stand on, under the figures.
f32 chart_bottom(const PerformanceOverlay::Box& at) {
    return at.y + PAD + FIGURES + CHART + 2;
}

f32 height_of(FrameMeter::Show shown) {
    return FIGURES + (shown == FrameMeter::Show::Chart ? CHART + PAD : 0);
}

} // namespace

void PerformanceOverlay::init(VmaAllocator allocator) {
    instances_.init(allocator, "Performance overlay", sizeof(UIInstance), 0);
}

PerformanceOverlay::Box PerformanceOverlay::box(FrameMeter::Show shown, u32 viewport_w,
                                                size_t lines) {
    // Between the economy and the buttons in the middle of the top; on a window that is too
    // narrow for that, under them.
    constexpr f32 LEFT = 345, BUTTONS = 95, BAR = 66;
    const bool room = LEFT + WIDTH <= static_cast<f32>(viewport_w) / 2 - BUTTONS;
    return {LEFT, room ? 4.0f : BAR, WIDTH,
            2 * PAD + height_of(shown) + LINE * static_cast<f32>(lines)};
}

std::vector<std::string> PerformanceOverlay::wrapped(
    const std::vector<std::string>& facts, f32 width,
    const std::function<f32(std::string_view)>& measure) {
    constexpr std::string_view ELLIPSIS = "\xE2\x80\xA6";
    std::vector<std::string> lines;
    for (size_t i = 0; i < facts.size(); ++i) {
        const std::string_view comma = i + 1 < facts.size() ? "," : "";
        std::string fact = fmt::format("{}{}", facts[i], comma);
        if (!lines.empty()) {
            std::string longer = fmt::format("{} {}", lines.back(), fact);
            if (measure(longer) <= width) {
                lines.back() = std::move(longer);
                continue;
            }
        }
        for (size_t end = facts[i].size(); end > 0 && measure(fact) > width;) {
            do --end; // to where its last character begins
            while (end > 0 && utf8::is_continuation(facts[i][end]));
            fact = fmt::format("{}{}{}", facts[i].substr(0, end), ELLIPSIS, comma);
        }
        lines.push_back(std::move(fact));
    }
    return lines;
}

void PerformanceOverlay::solid(f32 x, f32 y, f32 w, f32 h, u32 rgb, f32 alpha) {
    quads_.push_back({{x, y, w, h}, {0, 0, 1, 1},
                      {static_cast<f32>(rgb >> 16 & 0xFF) / 255.0f,
                       static_cast<f32>(rgb >> 8 & 0xFF) / 255.0f,
                       static_cast<f32>(rgb & 0xFF) / 255.0f, alpha}});
}

void PerformanceOverlay::text(FontAtlas& font, std::string_view text, f32 right, f32 baseline,
                              Ink ink, f32 pixel_scale) {
    // On whole pixels of the screen, as sharp as the font is.
    f32 pen = std::round((right - font.advance(text)) * pixel_scale) / pixel_scale;
    const std::array<f32, 3> colour = ink == Ink::Bright  ? std::array{0.94f, 0.94f, 0.94f}
                                      : ink == Ink::Quiet ? std::array{0.66f, 0.66f, 0.66f}
                                                          : std::array{0.98f, 0.70f, 0.08f};
    for (size_t at = 0; at < text.size();) {
        const auto& glyph = font.glyph(utf8::next(text, at));
        if (glyph.page) {
            figures_.push_back({{pen + glyph.x_offset, baseline + glyph.y_offset, glyph.width,
                                 glyph.height},
                                {glyph.u0, glyph.v0, glyph.u1, glyph.v1},
                                {colour[0], colour[1], colour[2], 1}});
            figure_pictures_.push_back(glyph.page);
        }
        pen += glyph.x_advance;
    }
}

void PerformanceOverlay::look_at_match() {
    if (match_ && (opened_ < 0 || FrameMeter::now() - asked_ >= ASK_EVERY)) of_match_ = match_();
}

void PerformanceOverlay::ask_context(FontCache& fonts) {
    said_ = context_ ? context_() : Context{};
    lines_.clear();
    auto* font = fonts.get("Arial", 10);
    if (!font) return;
    const auto add = [&](const std::vector<std::string>& facts) {
        auto lines = wrapped(facts, WIDTH - 2 * PAD,
                             [&](std::string_view words) { return font->advance(words); });
        std::move(lines.begin(), lines.end(), std::back_inserter(lines_));
    };
    said_.lines.insert(said_.lines.begin(), of_match_.begin(), of_match_.end());
    for (const auto& facts : said_.lines) add(facts);
    const size_t before = lines_.size();
    add(said_.strain);
    strain_lines_ = lines_.size() - before;
}

void PerformanceOverlay::write(FontCache& fonts, Box at, f32 pixel_scale) {
    const auto& now = figures_now_;
    const auto& facts = facts_now_;
    figures_.clear();
    figure_pictures_.clear();
    auto* label = fonts.get("Arial", 10);
    auto* value = fonts.get("Arial", 14);
    auto* large = fonts.get("Arial", 20);
    if (!label || !value || !large) return;

    // Everything ends at the right of its column, so no figure moves when another grows.
    const auto edge = [&](int column) {
        return at.x + PAD + static_cast<f32>(column + 1) * COLUMN;
    };
    const auto cell = [&](int column, int row, std::string_view name, std::string_view figure,
                          bool first = false) {
        const f32 right = edge(column);
        const f32 top = at.y + PAD + static_cast<f32>(row) * ROW;
        text(*label, name, right, top + 9, Ink::Quiet, pixel_scale);
        text(first ? *large : *value, figure, right, top + (first ? 27 : 24), Ink::Bright,
             pixel_scale);
    };
    using Part = FrameMeter::Part;
    const auto part = [&](Part p) { return ms(now.part_ms[static_cast<size_t>(p)]); };
    cell(0, 0, "fps", fmt::format("{:.0f}", now.fps), true);
    cell(1, 0, "slowest 1 %",
         now.slowest_ms > 0 ? fmt::format("{:.0f}", 1000 / now.slowest_ms) : "");
    cell(2, 0, "frame", ms(now.frame_ms));
    cell(3, 0, "slowest 1 %", ms(now.slowest_ms));

    cell(0, 1, "game", part(Part::Game));
    game_name_ = edge(0) - label->advance("game");
    cell(1, 1, "interface", part(Part::Interface));
    cell(2, 1, "scene", part(Part::Scene));
    cell(3, 1, "waiting", part(Part::Waiting));
    cell(4, 1, "graphics chip", now.chip_ms < 0 ? "-" : ms(now.chip_ms));

    cell(0, 2, now.asked > 0 ? fmt::format("ticks/s of {:.4g}", now.asked) : "ticks/s",
         now.asked > 0 ? fmt::format("{:.1f}", now.ticks_per_second) : "paused");
    cell(1, 2, "tick", ms(now.tick_ms));
    cell(2, 2, "slowest 1 %", ms(now.slowest_tick_ms));
    cell(3, 2, "may take", now.may_take_ms > 0 ? fmt::format("{:.4g} ms", now.may_take_ms) : "-");
    cell(4, 2, "script threads", fmt::format("{:.0f} %", 100 * now.scripts));

    cell(0, 3, "units", many(static_cast<f64>(facts.units)));
    cell(1, 3, "shots", many(static_cast<f64>(facts.shots)));
    cell(2, 3, "draw calls", many(now.draws));
    cell(3, 3, "triangles", many(static_cast<f64>(now.triangles)));
    cell(4, 3, "memory", said_.memory_mb > 0 ? gigabytes(said_.memory_mb) : "-");

    const f32 first = at.y + PAD + height_of(written_for_);
    for (size_t i = 0; i < lines_.size(); ++i)
        text(*label, lines_[i], at.x + PAD + label->advance(lines_[i]),
             first + LINE * static_cast<f32>(i) + 11,
             i + strain_lines_ < lines_.size() ? Ink::Quiet : Ink::Warning, pixel_scale);

    if (written_for_ == FrameMeter::Show::Chart)
        for (const f32 each : {1000 / 60.0f, 1000 / 120.0f})
            text(*label, fmt::format("{:.1f}", each), at.x + PAD + SCALE - 5,
                 chart_bottom(at) - each * CHART / CHART_MS + 4, Ink::Quiet, pixel_scale);
}

void PerformanceOverlay::chart(const FrameMeter& meter, Box at) {
    const f32 left = at.x + PAD + SCALE, right = at.x + at.w - PAD, bottom = chart_bottom(at);
    solid(left, bottom - CHART, right - left, CHART, GRID, 0.05f);
    // The last frame on the right, each a pixel wide.
    const auto count = std::min(meter.frames(), static_cast<size_t>(right - left));
    for (size_t n = 0; n < count; ++n) {
        const auto& frame = meter.frame(n);
        const f32 x = right - 1 - static_cast<f32>(n);
        const f32 high = std::min(frame.ms / CHART_MS, 1.0f) * CHART;
        const f32 game = std::min(frame.part[0] / CHART_MS * CHART, high);
        // A little over: a screen of 60 pictures a second does not hold 16.67 to the dot.
        const u32 colour = frame.ms <= 17.5f ? GOOD : frame.ms <= 34.5f ? SLOW : BAD;
        solid(x, bottom - high, 1, high - game, colour, colour == GOOD ? 0.6f : 0.9f);
        if (game > 0) solid(x, bottom - game, 1, game, GAME, 1);
    }
    for (const f32 each : {1000 / 60.0f, 1000 / 120.0f})
        solid(left, std::round(bottom - each * CHART / CHART_MS), right - left, 1, GRID, 0.35f);
}

void PerformanceOverlay::update(FrameMeter& meter, FontCache& fonts, VkDescriptorSet white,
                                u32 viewport_w, f32 pixel_scale, u32 frame_index,
                                const std::function<Facts()>& facts) {
    frame_ = frame_index;
    const auto shown = meter.shown();
    const f64 now = FrameMeter::now();
    const bool opens = opened_ < 0;
    if (opens) opened_ = now;
    const bool write_anew = opens || shown != written_for_ || now >= written_ + WRITE_EVERY ||
                            pixel_scale != written_scale_ || viewport_w != written_width_;
    // Each takes a part of a millisecond, so they have a frame each; unless frames are so slow
    // that there is always something to write.
    const f64 since = now - asked_;
    if (opens || pixel_scale != written_scale_ ||
        since >= (write_anew ? 2 * ASK_EVERY : ASK_EVERY)) {
        ask_context(fonts);
        asked_ = now;
    }
    if (write_anew) written_lines_ = lines_.size();
    const Box at = box(shown, viewport_w, written_lines_);
    if (write_anew) {
        figures_now_ = meter.figures_at(now);
        facts_now_ = facts();
        written_ = now;
        written_for_ = shown;
        written_scale_ = pixel_scale;
        written_width_ = viewport_w;
        write(fonts, at, pixel_scale);
        // By now there is a second to speak of.
        if (!logged_ && now >= opened_ + 1) {
            log("is open");
            logged_ = true;
        }
    }

    quads_.clear();
    runs_.clear();
    solid(at.x, at.y, at.w, at.h, PANEL, 0.84f);
    if (shown == FrameMeter::Show::Chart) {
        chart(meter, at);
        // The part of a bar that is the game's, by its name.
        solid(game_name_ - 10, at.y + PAD + ROW + 2, 6, 6, GAME, 1);
    }
    runs_.push_back({white, 0, static_cast<u32>(quads_.size())});
    for (size_t i = 0; i < figures_.size(); ++i) {
        if (runs_.back().picture != figure_pictures_[i])
            runs_.push_back({figure_pictures_[i], static_cast<u32>(quads_.size()), 0});
        ++runs_.back().count;
        quads_.push_back(figures_[i]);
    }
    instances_.write(frame_, std::span<const UIInstance>(quads_));
}

void PerformanceOverlay::render(VkCommandBuffer cmd, VkPipelineLayout layout,
                                const UIViewport& view) const {
    const f32 push[2] = {view.push_w(), view.push_h()};
    vkCmdPushConstants(cmd, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), push);
    const VkRect2D scissor = view.full_scissor();
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    const VkBuffer buffer = instances_.buffer(frame_);
    const VkDeviceSize offset = 0;
    if (!buffer) return;
    vkCmdBindVertexBuffers(cmd, 0, 1, &buffer, &offset);
    for (const auto& run : runs_) {
        const u32 count = instances_.fitting(frame_, run.first, run.count);
        if (!run.picture || !count) continue;
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1,
                                &run.picture, 0, nullptr);
        cmd_draw(cmd, 6, count, 0, run.first);
    }
}

void PerformanceOverlay::closed() {
    if (opened_ < 0) return;
    log("is closed");
    opened_ = -1;
    logged_ = false;
}

void PerformanceOverlay::log(std::string_view what) const {
    const auto& f = figures_now_;
    const auto part = [&](FrameMeter::Part p) { return f.part_ms[static_cast<size_t>(p)]; };
    using Part = FrameMeter::Part;
    std::string rest;
    if (f.chip_ms >= 0) rest += fmt::format("; graphics chip {:.1f} ms", f.chip_ms);
    if (f.asked > 0)
        rest += fmt::format("; {:.1f} ticks a second of {:.4g}, a tick {:.1f} ms (slowest 1 %: "
                            "{:.1f}) of {:.4g}, script threads {:.0f} %",
                            f.ticks_per_second, f.asked, f.tick_ms, f.slowest_tick_ms,
                            f.may_take_ms, 100 * f.scripts);
    spdlog::info("[speed] The performance overlay {}: {:.0f} frames a second (slowest 1 %: {:.0f}), "
                 "a frame {:.1f} ms: game {:.1f}, interface {:.1f}, scene {:.1f}, waiting {:.1f}{}; "
                 "{} units, {} shots, {} draw calls, {} triangles{}",
                 what, f.fps, f.slowest_ms > 0 ? 1000 / f.slowest_ms : 0, f.frame_ms,
                 part(Part::Game), part(Part::Interface), part(Part::Scene), part(Part::Waiting),
                 rest, facts_now_.units, facts_now_.shots, f.draws, f.triangles,
                 said_.memory_mb > 0 ? ", " + gigabytes(said_.memory_mb) : "");
    for (const auto& facts : said_.lines) spdlog::info("[speed] {}", fmt::join(facts, ", "));
    if (!said_.strain.empty()) spdlog::info("[speed] {}", fmt::join(said_.strain, ", "));
}

} // namespace osc::renderer
