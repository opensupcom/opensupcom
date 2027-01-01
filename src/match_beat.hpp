#pragma once
/// A beat of the match for whoever watches it: calculated on one thread and heard and seen on another, or
/// all on one.

#include "core/sound_orders.hpp"
#include "core/types.hpp"
#include "lua/lua_value.hpp"

#include <memory>
#include <optional>
#include <random>

namespace osc::picture {
class PictureSource;
struct Picture;
} // namespace osc::picture

namespace osc {

struct BootContext;

struct Beat {
    std::optional<lua::LuaValue> sync; ///< for the interface's scripts
    SoundOrders sounds;                ///< heard when the picture is seen
    std::shared_ptr<const picture::Picture> picture;
    f64 ms = 0;         ///< the match alone
    u64 scripts_us = 0; ///< ThreadManager::lua_resume_us_total after it
    bool last = false;  ///< the match is over, or its recording
};

/// The next one of the match on the screen, or of the recording that is played there. `viewer` as for
/// PictureSource::now(). Only where the match belongs to the caller.
Beat calculate_beat(const BootContext& ctx, picture::PictureSource& pictures, i32 viewer);

/// The match goes on by a tick, and by nothing else of a beat.
void play_tick(const BootContext& ctx);

/// For tests that look for what goes wrong only now and then: pauses of up to some hundredths of a second
/// at the places where they are asked for. OSC_STAGE_ODD_MOMENTS is the number that they are drawn from,
/// and without it there are none.
class OddMoments {
public:
    explicit OddMoments(u32 which);
    void pause();

private:
    bool on_ = false;
    std::mt19937 draw_;
};

} // namespace osc
