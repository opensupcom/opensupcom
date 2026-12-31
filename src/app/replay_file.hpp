#pragma once

#include "core/result.hpp"
#include "core/types.hpp"
#include "lua/session_config.hpp"
#include "sim/sim_input.hpp"
#include "sim/sync_parts.hpp"

#include <string>
#include <string_view>
#include <vector>

// A match in a file (.OSCReplay): how it began, what each player has sent into it and when, and now
// and then a checksum, which says of a match that is played from it whether it is the same one.
// docs/architecture/replays.md has the layout.

namespace osc {

/// Another one whenever the layout changes, here or in what it is made of (command_codec.hpp,
/// lua_value.hpp) or in what the checksums are of. 1 and 2 had orders only, 3 one number for the whole match.
inline constexpr u32 kReplayFormat = 4;

inline constexpr u32 kTicksPerChecksum = 10;

/// Everything that decides how a match begins, and what it was played with.
struct ReplayHead {
    std::string version; // of this program, "0.1.1"
    std::string commit;
    bool faf = false;
    std::string game;    // whose files, "FAF 3836"
    u32 scripts = 0;     // checksums, see app/replay.cpp
    u32 map = 0;
    u32 seed = 0;
    u32 players = 1;     // SessionManager::set_players
    u32 ticks_between_collections = 1;
    lua::SessionConfig config;

    bool operator==(const ReplayHead&) const = default;
};

struct Replay {
    struct Input {
        u32 tick; ///< it was sent after this one and before the next
        sim::SimInput input;
    };
    enum class End : u8 {
        BrokeOff = 0, ///< the program has not come to write one
        Left = 1,
        GameOver = 2, ///< the scripts had ended the game
    };

    ReplayHead head;
    std::vector<Input> inputs;             ///< in their order
    std::vector<sim::SyncParts> checksums; ///< the first before the first tick, then after every tenth
    u32 last_tick = 0;
    End end = End::BrokeOff;
};

std::vector<u8> replay_head(const ReplayHead& head);
std::vector<u8> replay_input(u32 tick, const sim::SimInput& input);
std::vector<u8> replay_checksum(u32 tick, const sim::SyncParts& parts);
std::vector<u8> replay_end(u32 tick, Replay::End end);

/// What is behind a place that makes no sense is left out, as if the file ended there: so a match
/// that broke off can be played up to that moment. An error only for a file of another format or
/// without a whole head. `name` is for its text.
Result<Replay> read_replay(const std::vector<u8>& bytes, std::string_view name);

} // namespace osc
